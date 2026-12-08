#ifdef USE_CUDA
#define WIN32_LEAN_AND_MEAN
#define _WINSOCKAPI_
#include <winsock2.h>
#include <Windows.h>

#include <fstream>
#include <iostream>
#include <opencv2/opencv.hpp>
#include <opencv2/core/cuda_stream_accessor.hpp>
#include <opencv2/cudaimgproc.hpp>
#include <opencv2/cudawarping.hpp>
#include <opencv2/dnn.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <limits>
#include <numeric>
#include <vector>
#include <queue>
#include <mutex>
#include <stdexcept>
#include <sstream>

#include "trt_detector.h"
#include "nvinf.h"
#include "aimbot_tracy.h"
#include "tensorrt/trt_monitor.h"
#include "sunone_aimbot_2.h"
#include "other_tools.h"
#include "postProcess.h"
#include "cuda_preprocess.h"
#include "capture.h"
#include "nodes/vision_runtime.h"
#include "runtime/input_state.h"

int model_quant;
std::vector<float> outputData;

static bool error_logged = false;
// One-shot preprocess geometry snapshot, printed once per process (first GPU
// preprocess call) so the log always carries the real buffer layout.
static std::atomic<bool> preprocessGeometryLogged{false};

// One-shot CUDA error tracer: consume the per-thread error at each checkpoint so
// the first failing step is named, then keep consuming without logging.
static void traceCudaError(const char* where)
{
    static std::atomic<bool> reported{false};
    if (!config.verbose) return;
    const cudaError_t err = cudaGetLastError();
    if (err != cudaSuccess && !reported.exchange(true, std::memory_order_relaxed))
        std::cerr << "[CUDA-TRACE] first failing step: " << where
                  << " -> " << cudaGetErrorString(err) << std::endl;
}

namespace {
bool tryGetDimInt(int64_t value, int* out)
{
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        return false;
    *out = static_cast<int>(value);
    return true;
}

bool tryGetPositiveDimInt(int64_t value, int* out)
{
    if (value <= 0)
        return false;
    return tryGetDimInt(value, out);
}

TrtBuildOptions buildOptions(const NodeGraph::Node& node,int width,int height)
{
    TrtBuildOptions options;
    options.fixedInputSize=NodeGraph::parameter(node,"fixed_input_size")!=0;
    options.enableFp16=NodeGraph::parameter(node,"export_enable_fp16")!=0;
    options.enableFp8=NodeGraph::parameter(node,"export_enable_fp8")!=0;
    options.inputWidth=width;options.inputHeight=height;
    options.minProfileSize=static_cast<int>(NodeGraph::parameter(node,"trt_profile_min_size"));
    options.optProfileSize=static_cast<int>(NodeGraph::parameter(node,"trt_profile_opt_size"));
    options.maxProfileSize=static_cast<int>(NodeGraph::parameter(node,"trt_profile_max_size"));
    // Optional explicit override; absent key keeps auto (0 dev / 3 release).
    // parameter() would return 0 for a missing key, so probe the map directly.
    if(const auto explicitLevel=node.parameters.find("trt_opt_level");explicitLevel!=node.parameters.end())
        options.optimizationLevel=static_cast<int>(explicitLevel->second);
    return options;
}

} // namespace

TrtDetector::TrtDetector()
    : frameReady(false),
    shouldExit(false),
    useCudaGraph(false),
    cudaGraphCaptured(false),
    cudaGraph(nullptr),
    cudaGraphExec(nullptr),
    inputBufferDevice(nullptr),
    img_scale(1.0f),
    numClasses(0)
{
    stream = nullptr;
    // NonBlocking: a blocking stream implicitly synchronizes with the legacy
    // (NULL) stream. While a blocking stream is capturing a CUDA graph, CUDA
    // makes the legacy stream unusable, so the DDA capture thread's
    // cudaGraphicsMapResources/cudaMemcpy2DFromArray on stream 0 fails
    // (cudaErrorStreamCaptureImplicit). A non-blocking stream decouples the
    // inference stream from the legacy stream; with ThreadLocal capture the
    // capture thread's interop work is then unaffected.
    const cudaError_t streamError = cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking);
    if (streamError != cudaSuccess)
    {
        // The global detector (sunone_aimbot_2.cpp:58) is constructed during
        // static initialization, where an exception means std::terminate before
        // FatalExit. Log it, keep the stream null, and fail from initialize().
        std::cerr << "[Detector] CUDA inference stream creation failed: "
            << cudaGetErrorString(streamError) << std::endl;
        stream = nullptr;
    }
}

TrtDetector::~TrtDetector()
{
    requestStop();
    destroyCudaGraph();
    freePinnedOutputs();

    for (auto& binding : inputBindings) if (binding.second) cudaFree(binding.second);
    for (auto& binding : outputBindings) if (binding.second) cudaFree(binding.second);
    if (inputBufferDevice) cudaFree(inputBufferDevice);
    if (preprocessStartEvent) cudaEventDestroy(preprocessStartEvent);
    if (inferenceStartEvent) cudaEventDestroy(inferenceStartEvent);
    if (inferenceCompleteEvent) cudaEventDestroy(inferenceCompleteEvent);
    if (copyCompleteEvent) cudaEventDestroy(copyCompleteEvent);
    if (stream) cudaStreamDestroy(stream);
}

void TrtDetector::requestStop()
{
    shouldExit = true;
    inferenceCV.notify_all();
}

bool TrtDetector::isInitialized() const
{
    if(!context||inputNames.empty()||outputNames.empty())return false;
    for(const auto& name:inputNames){const auto found=inputBindings.find(name);if(found==inputBindings.end()||!found->second)return false;}
    for(const auto& name:outputNames){const auto found=outputBindings.find(name);const auto host=pinnedOutputBuffers.find(name);
        if(found==outputBindings.end()||!found->second||host==pinnedOutputBuffers.end()||!host->second)return false;}
    return true;
}

void TrtDetector::freePinnedOutputs()
{
    for (auto& kv : pinnedOutputBuffers)
    {
        if (kv.second&&pinnedOutputNames.count(kv.first))
            cudaFreeHost(kv.second);
    }
    pinnedOutputBuffers.clear();
    pinnedOutputNames.clear();pageableOutputBuffers.clear();
}

void TrtDetector::allocatePinnedOutputs()
{
    freePinnedOutputs();

    for (const auto& name : outputNames)
    {
        const size_t bytes = outputSizes[name];
        if (bytes == 0) continue;

        void* hostPtr = nullptr;
        if(!pinnedOutputsEnabled)
        {
            auto& buffer=pageableOutputBuffers[name];buffer.resize(bytes);
            pinnedOutputBuffers[name]=buffer.data();continue;
        }
        cudaError_t err = cudaHostAlloc(&hostPtr, bytes, cudaHostAllocDefault);
        if (err != cudaSuccess)
        {
            std::cerr << "[Detector] cudaHostAlloc failed for output " << name
                << " (" << bytes << " bytes): " << cudaGetErrorString(err) << std::endl;
            continue;
        }

        pinnedOutputBuffers[name] = hostPtr;
        pinnedOutputNames.insert(name);

        if (config.verbose)
        {
            std::cout << "[Detector] Allocated pinned host buffer for output " << name
                << ": " << bytes << " bytes" << std::endl;
        }
    }
}

void TrtDetector::destroyCudaGraph()
{
    if (cudaGraphExec)
    {
        cudaGraphExecDestroy(cudaGraphExec);
        cudaGraphExec = nullptr;
    }
    if (cudaGraph)
    {
        cudaGraphDestroy(cudaGraph);
        cudaGraph = nullptr;
    }
    cudaGraphCaptured = false;
}

void TrtDetector::captureCudaGraph()
{
    if (!useCudaGraph || cudaGraphCaptured) return;
    // CUDA-graphs require static shapes + pinned outputs. The graph captures
    // inference + DToH only; OpenCV preprocess stays outside (not capturable)
    // but runs on the same stream, fused as cvtColor/resize/convertTo + the
    // hwc_to_chw_norm kernel back-to-back before the graph launch.
    if (!pinnedOutputsEnabled) return;

    destroyCudaGraph();

    cudaStreamSynchronize(stream);

    // Blank warmup enqueue (autotune + lazy init) BEFORE capture. Never capture
    // the first-ever enqueue: kernels, tactics and addresses must be settled.
    if (!context->enqueueV3(stream))
    {
        std::cerr << "[Detector] Warmup enqueue failed, skipping CUDA graph." << std::endl;
        return;
    }
    cudaStreamSynchronize(stream);

    // Thread-local capture: only work issued by this thread on this stream is
    // baked into the graph; potentially unsafe calls from other threads are
    // ignored by the capture. Global mode does not capture foreign streams
    // either: it forbids potentially unsafe calls in every thread for the whole
    // capture window, so the capture thread's Map/memcpy/Unmap on the NULL
    // stream would be rejected (cudaThreadExchangeStreamCaptureMode).
    cudaError_t st = cudaStreamBeginCapture(stream, cudaStreamCaptureModeThreadLocal);
    if (st != cudaSuccess) {
        std::cerr << "[Detector] BeginCapture failed: "
            << cudaGetErrorString(st) << std::endl;
        return;
    }

    context->enqueueV3(stream);
    // No cudaEventRecord inside the capture window: an event recorded during a
    // capture becomes a graph node, is no longer "recorded" on the stream for the
    // API, and cudaEventElapsedTime() on it returns invalid argument. The timing
    // events are recorded around the graph launch in inferGraphFrame() instead.

    for (const auto& name : outputNames)
        if (pinnedOutputBuffers.count(name))
            cudaMemcpyAsync(pinnedOutputBuffers[name],
                outputBindings[name],
                outputSizes[name],
                cudaMemcpyDeviceToHost,
                stream);

    st = cudaStreamEndCapture(stream, &cudaGraph);
    if (st != cudaSuccess) {
        std::cerr << "[Detector] EndCapture failed: "
            << cudaGetErrorString(st) << std::endl;
        return;
    }

    st = cudaGraphInstantiate(&cudaGraphExec, cudaGraph, 0);
    if (st != cudaSuccess) {
        std::cerr << "[Detector] GraphInstantiate failed: "
            << cudaGetErrorString(st) << std::endl;
        cudaGraphDestroy(cudaGraph);
        cudaGraph = nullptr;
        return;
    }

    cudaGraphCaptured = true;
}

inline void TrtDetector::launchCudaGraph()
{
    auto err = cudaGraphLaunch(cudaGraphExec, stream);
    if (err != cudaSuccess)
    {
        std::cerr << "[Detector] GraphLaunch failed: " << cudaGetErrorString(err) << std::endl;
    }
}

void TrtDetector::getInputNames()
{
    inputNames.clear();
    inputSizes.clear();

    for (int i = 0; i < engine->getNbIOTensors(); ++i)
    {
        const char* name = engine->getIOTensorName(i);
        if (engine->getTensorIOMode(name) == nvinfer1::TensorIOMode::kINPUT)
        {
            inputNames.emplace_back(name);
            if (config.verbose)
            {
                std::cout << "[Detector] Detected input: " << name << std::endl;
            }
        }
    }
}

void TrtDetector::getOutputNames()
{
    outputNames.clear();
    outputSizes.clear();
    outputTypes.clear();
    outputShapes.clear();

    for (int i = 0; i < engine->getNbIOTensors(); ++i)
    {
        const char* name = engine->getIOTensorName(i);
        if (engine->getTensorIOMode(name) == nvinfer1::TensorIOMode::kOUTPUT)
        {
            outputNames.emplace_back(name);
            outputTypes[name] = engine->getTensorDataType(name);

            if (config.verbose)
            {
                std::cout << "[Detector] Detected output: " << name << std::endl;
            }
        }
    }
}

void TrtDetector::getBindings()
{
    for (auto& binding : inputBindings)
    {
        if (binding.second) cudaFree(binding.second);
    }
    inputBindings.clear();

    for (auto& binding : outputBindings)
    {
        if (binding.second) cudaFree(binding.second);
    }
    outputBindings.clear();

    for (const auto& name : inputNames)
    {
        size_t size = inputSizes[name];
        if (size > 0)
        {
            void* ptr = nullptr;

            cudaError_t err = cudaMalloc(&ptr, size);
            if (err == cudaSuccess)
            {
                inputBindings[name] = ptr;
                if (config.verbose)
                {
                    std::cout << "[Detector] Allocated " << size << " bytes for input " << name << std::endl;
                }
            }
            else
            {
                std::cerr << "[Detector] Failed to allocate input memory: " << cudaGetErrorString(err) << std::endl;
            }
        }
    }

    for (const auto& name : outputNames)
    {
        size_t size = outputSizes[name];
        if (size > 0) {
            void* ptr = nullptr;
            cudaError_t err = cudaMalloc(&ptr, size);
            if (err == cudaSuccess)
            {
                outputBindings[name] = ptr;
                if (config.verbose)
                {
                    std::cout << "[Detector] Allocated " << size << " bytes for output " << name << std::endl;
                }
            }
            else
            {
                std::cerr << "[Detector] Failed to allocate output memory: " << cudaGetErrorString(err) << std::endl;
            }
        }
    }
}

void TrtDetector::initialize(const std::string& modelFile,const NodeGraph::Node& settings,int width,int height)
{
    // Deferred constructor failure: the constructor runs during static init and
    // must not throw, so the stream error surfaces here, where it is catchable.
    if (!stream)
        throw std::runtime_error("CUDA inference stream is unavailable; detector cannot run.");

    destroyCudaGraph();
    context.reset();engine.reset();runtime.reset();inputNames.clear();outputNames.clear();
    inferenceSettings=settings;inferenceWidth=width;inferenceHeight=height>0?height:width;
    pinnedOutputsEnabled=NodeGraph::parameter(settings,"use_pinned_memory")!=0;
    runtime.reset(nvinfer1::createInferRuntime(gLogger));
    if(!runtime)throw std::runtime_error("TensorRT runtime creation failed.");
    loadEngine(modelFile);
    if (!engine)
    {
        std::cerr << "[Detector] Engine loading failed" << std::endl;
        return;
    }

    context.reset(engine->createExecutionContext());
    if (!context)
    {
        std::cerr << "[Detector] Context creation failed" << std::endl;
        return;
    }

    getInputNames();
    getOutputNames();
    if (inputNames.empty())
    {
        std::cerr << "[Detector] No input tensors found" << std::endl;
        return;
    }
    inputName = inputNames[0];

    nvinfer1::Dims modelInputDims = engine->getTensorShape(inputName.c_str());
    if(modelInputDims.nbDims!=4||(modelInputDims.d[0]>0&&modelInputDims.d[0]!=1)||
        (modelInputDims.d[1]>0&&modelInputDims.d[1]!=3))
        throw std::runtime_error("Inference requires a single NCHW RGB image input.");
    bool isStatic = true;
    for (int i = 0; i < modelInputDims.nbDims; ++i)
        if (modelInputDims.d[i] <= 0) isStatic = false;

    nvinfer1::Dims inputDims = modelInputDims;
    if (!isStatic)
    {
        nvinfer1::Dims4 newShape{ 1, 3, inferenceHeight, inferenceWidth };
        if (!context->setInputShape(inputName.c_str(), newShape)||!context->allInputDimensionsSpecified())
        {
            throw std::runtime_error("The frame size is outside this TensorRT engine's input profile.");
        }
        inputDims = context->getTensorShape(inputName.c_str());
    }
    else
    {
        inputDims = context->getTensorShape(inputName.c_str());
    }

    inputSizes.clear();
    outputSizes.clear();
    outputShapes.clear();
    outputTypes.clear();
    fp16OutputScratch.clear();

    for (const auto& inName : inputNames)
    {
        nvinfer1::Dims d = context->getTensorShape(inName.c_str());
        nvinfer1::DataType dt = engine->getTensorDataType(inName.c_str());
        inputSizes[inName] = getSizeByDim(d) * getElementSize(dt);
    }
    for (const auto& outName : outputNames)
    {
        nvinfer1::Dims d = context->getTensorShape(outName.c_str());
        nvinfer1::DataType dt = engine->getTensorDataType(outName.c_str());
        outputSizes[outName] = getSizeByDim(d) * getElementSize(dt);
        std::vector<int64_t> shape(d.nbDims);
        for (int j = 0; j < d.nbDims; ++j) shape[j] = d.d[j];
        outputShapes[outName] = std::move(shape);
        outputTypes[outName] = dt;
    }

    getBindings();

    allocatePinnedOutputs();

    if (!outputNames.empty())
    {
        const std::string& mainOut = outputNames[0];
        nvinfer1::Dims outDims = context->getTensorShape(mainOut.c_str());
        const int64_t outChannels = (outDims.nbDims >= 2) ? outDims.d[outDims.nbDims - 2] : 0;
        const int64_t classes64 = (outChannels > 4) ? (outChannels - 4) : 1;
        int classes = 0;
        if (!tryGetDimInt(classes64, &classes) || classes <= 0)
        {
            numClasses = 0;
        }
        else
        {
            numClasses = classes;
        }
    }

    int c = 0;
    int h = 0;
    int w = 0;
    if (!tryGetPositiveDimInt(inputDims.d[1], &c)
        || !tryGetPositiveDimInt(inputDims.d[2], &h)
        || !tryGetPositiveDimInt(inputDims.d[3], &w))
    {
        std::cerr << "[Detector] Invalid input dimensions" << std::endl;
        return;
    }

    img_scale = static_cast<float>(inferenceWidth) / w;
    imageScaleY=static_cast<double>(inferenceHeight)/h;
    // Static 1x3x320x320 contract: net size comes from the engine. Letterbox
    // scale/pads are refreshed on every preprocess call (source may vary);
    // img_scale/imageScaleY kept for telemetry/compat (uniform scale ≈ img_scale
    // when the source is square, which detection_resolution guarantees).
    netInputWidth=w;netInputHeight=h;
    letterboxScale=std::min(static_cast<float>(w)/std::max(1,inferenceWidth),
        static_cast<float>(h)/std::max(1,inferenceHeight));
    letterboxPadX=(static_cast<float>(w)-inferenceWidth*letterboxScale)*0.5f;
    letterboxPadY=(static_cast<float>(h)-inferenceHeight*letterboxScale)*0.5f;
    letterboxSrcWidth=inferenceWidth;letterboxSrcHeight=inferenceHeight;
    efficientNmsDetected=false;

    gpuResizedBuffer.create(h, w, CV_8UC3);
    gpuFloatBuffer.create(h, w, CV_32FC3);
    cvStream = cv::cuda::StreamAccessor::wrapStream(stream);

    cpuResizedBuffer.create(h, w, CV_8UC3);
    cpuFloatBuffer.create(h, w, CV_32FC3);
    inputHostBuffer.resize(static_cast<size_t>(c) * static_cast<size_t>(h) * static_cast<size_t>(w));

    for (const auto& n : inputNames)
        context->setTensorAddress(n.c_str(), inputBindings[n]);
    for (const auto& n : outputNames)
        context->setTensorAddress(n.c_str(), outputBindings[n]);

    if (preprocessStartEvent) cudaEventDestroy(preprocessStartEvent);
    if (inferenceStartEvent) cudaEventDestroy(inferenceStartEvent);
    if (inferenceCompleteEvent) cudaEventDestroy(inferenceCompleteEvent);
    if (copyCompleteEvent) cudaEventDestroy(copyCompleteEvent);

    preprocessStartEvent = nullptr;
    inferenceStartEvent = nullptr;
    inferenceCompleteEvent = nullptr;
    copyCompleteEvent = nullptr;

    // Event creation must not be assumed: a null event makes cudaEventRecord /
    // cudaEventSynchronize / cudaEventElapsedTime return "invalid argument" and
    // leaves the D2H copy unsynchronized (stale TensorRT outputs).
    const cudaError_t preprocessEventError = cudaEventCreate(&preprocessStartEvent);
    const cudaError_t inferenceEventError = cudaEventCreate(&inferenceStartEvent);
    const cudaError_t inferenceDoneEventError = cudaEventCreate(&inferenceCompleteEvent);
    const cudaError_t copyEventError = cudaEventCreate(&copyCompleteEvent);
    if (config.verbose)
    {
        std::cerr << "[Detector] timing events: preprocessStart=" << static_cast<const void*>(preprocessStartEvent)
            << " inferenceStart=" << static_cast<const void*>(inferenceStartEvent)
            << " inferenceComplete=" << static_cast<const void*>(inferenceCompleteEvent)
            << " copyComplete=" << static_cast<const void*>(copyCompleteEvent)
            << std::endl;
    }
    const cudaError_t eventError = preprocessEventError != cudaSuccess ? preprocessEventError
        : inferenceEventError != cudaSuccess ? inferenceEventError
        : inferenceDoneEventError != cudaSuccess ? inferenceDoneEventError
        : copyEventError;
    if (eventError != cudaSuccess)
        throw std::runtime_error(std::string("CUDA timing event creation failed: ") + cudaGetErrorString(eventError));

    useCudaGraph = NodeGraph::parameter(settings,"use_cuda_graph")!=0&&pinnedOutputsEnabled;
    if (useCudaGraph)
    {
        captureCudaGraph();
    }

    if (config.verbose)
    {
        std::cout << "[Detector] Initialized. ModelStatic=" << std::boolalpha << isStatic
            << ", NetInput=" << h << "x" << w << " (scale=" << img_scale << ")" << std::endl;
    }
}

size_t TrtDetector::getSizeByDim(const nvinfer1::Dims& dims)
{
    size_t size = 1;
    for (int i = 0; i < dims.nbDims; ++i)
    {
        if (dims.d[i] < 0) return 0;
        size *= dims.d[i];
    }
    return size;
}

size_t TrtDetector::getElementSize(nvinfer1::DataType dtype)
{
    switch (dtype)
    {
    case nvinfer1::DataType::kFLOAT: return 4;
    case nvinfer1::DataType::kHALF: return 2;
    case nvinfer1::DataType::kINT32: return 4;
    case nvinfer1::DataType::kINT8: return 1;
    default: return 0;
    }
}

void TrtDetector::loadEngine(const std::string& modelFile)
{
    std::lock_guard<std::recursive_mutex> buildLock(gTrtBuildMutex);
    const auto path=std::filesystem::u8path(modelFile);
    auto extension=path.extension().string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char value){return static_cast<char>(std::tolower(value));});
    if(extension==".engine")
    {
        engine.reset(loadEngineFromFile(modelFile,runtime.get()));
        return;
    }
    if(extension!=".onnx")throw std::runtime_error("TensorRT requires an ONNX model or a prebuilt engine.");
    const auto options=buildOptions(inferenceSettings,inferenceWidth,inferenceHeight);
    const auto cachedPath=trtEngineCachePath(modelFile,options);
    if(fileExists(cachedPath))engine.reset(loadEngineFromFile(cachedPath,runtime.get()));
    if(engine)return;
    engine.reset(buildEngineFromOnnx(modelFile,gLogger,options,*runtime));
    if(!engine)return;
    std::unique_ptr<nvinfer1::IHostMemory> serialized(engine->serialize());
    if(!serialized)return;
    // A model can still run when its directory is read-only; cache writes are
    // an optimization rather than a requirement for graph evaluation.
    std::ofstream output(cachedPath,std::ios::binary|std::ios::trunc);
    if(output)
    {
        output.write(static_cast<const char*>(serialized->data()),static_cast<std::streamsize>(serialized->size()));
        if(output)std::cout << "[TensorRT] Node engine cached: " << cachedPath << std::endl;
    }
}

void TrtDetector::processFrame(const cv::Mat& detection_frame,const cv::Mat& source_frame,
    std::chrono::steady_clock::time_point timestamp)
{
    const auto generation=detectionBuffer.currentGeneration();
    detectionBuffer.withCurrentGeneration(generation,[&] {
        auto packet=NodeVision::makeFrame(detection_frame,source_frame,timestamp,generation);
        std::lock_guard<std::mutex> lock(inferenceMutex);
        currentGraphFrame=std::move(packet);frameReady=true;inferenceCV.notify_one();
    });
}

void TrtDetector::processFrameGpu(const cv::cuda::GpuMat& image,std::chrono::steady_clock::time_point timestamp)
{
    const auto generation=detectionBuffer.currentGeneration();
    detectionBuffer.withCurrentGeneration(generation,[&] {
        auto packet=NodeVision::makeFrameGpu(image,timestamp,generation);
        std::lock_guard<std::mutex> lock(inferenceMutex);
        currentGraphFrame=std::move(packet);frameReady=true;inferenceCV.notify_one();
    });
}

std::vector<Detection> TrtDetector::detect(const cv::Mat& frame,const NodeGraph::Node& settings)
{
    return inferGraphFrame(frame,cv::cuda::GpuMat(),settings);
}

std::vector<Detection> TrtDetector::detect(const NodeGraph::FrameStream& frame,const NodeGraph::Node& settings)
{
    traceCudaError("detect:entry-noop");
    const auto storage=NodeVision::storage(frame);
    if(!storage)return {};
    if(frame->gpu&&!storage->gpu.empty())return inferGraphFrame(cv::Mat(),storage->gpu,settings);
    return inferGraphFrame(NodeVision::cpuImage(frame),cv::cuda::GpuMat(),settings);
}

std::vector<Detection> TrtDetector::inferGraphFrame(const cv::Mat& cpu,const cv::cuda::GpuMat& gpu,const NodeGraph::Node& settings)
{
    AIMBOT_ZONE;
    std::vector<Detection> detections;
    if(!isInitialized()||(cpu.empty()&&gpu.empty()))return detections;
    inferenceSettings=settings;
    auto checked=[](cudaError_t result,const char* operation) {
        if(result!=cudaSuccess)throw std::runtime_error(std::string(operation)+": "+cudaGetErrorString(result));
    };
    traceCudaError("detect:start");
    checked(cudaEventRecord(preprocessStartEvent,stream),"Preprocess timing");
    traceCudaError("detect:eventRecord preprocessStart");
    if(!gpu.empty())preProcess(gpu);else preProcess(cpu);
    checked(cudaEventRecord(inferenceStartEvent,stream),"Inference timing");
    if(useCudaGraph&&cudaGraphCaptured)
    {
        launchCudaGraph();
        traceCudaError("detect:launchCudaGraph");
        // Timing events stay OUTSIDE the graph (see captureCudaGraph): on the
        // stream timeline inferenceStart (recorded just above) marks the graph
        // launch, so inferenceMs covers inference + the D2H copies baked into the
        // graph, and copyMs is ~0 by construction. The non-graph path below keeps
        // its original split (enqueue, then copies, then copyComplete).
        checked(cudaEventRecord(inferenceCompleteEvent,stream),"Inference completion");
        traceCudaError("detect:eventRecord inferenceComplete");
        checked(cudaEventRecord(copyCompleteEvent,stream),"Copy timing");
        traceCudaError("detect:eventRecord copyComplete");
    }
    else
    {
        if(!context->enqueueV3(stream))throw std::runtime_error("TensorRT enqueue failed.");
        traceCudaError("detect:enqueueV3");
        checked(cudaEventRecord(inferenceCompleteEvent,stream),"Inference completion");
        traceCudaError("detect:eventRecord inferenceComplete");
        for(const auto& name:outputNames)
        {
            const auto host=pinnedOutputBuffers.find(name);
            if(host==pinnedOutputBuffers.end()||!host->second)throw std::runtime_error("Missing model output buffer.");
            checked(cudaMemcpyAsync(host->second,outputBindings[name],outputSizes[name],cudaMemcpyDeviceToHost,stream),"Output copy");
            traceCudaError("detect:memcpyDtoH");
        }
        checked(cudaEventRecord(copyCompleteEvent,stream),"Copy completion");
        traceCudaError("detect:eventRecord copyComplete");
    }
    checked(cudaEventSynchronize(copyCompleteEvent),"Inference execution");
    traceCudaError("detect:eventSync copyComplete");
    const auto postStarted=std::chrono::steady_clock::now();
    for(const auto& name:outputNames)
    {
        const auto host=pinnedOutputBuffers.find(name);
        if(host==pinnedOutputBuffers.end()||!host->second)continue;
        if(outputTypes[name]==nvinfer1::DataType::kHALF)
        {
            const size_t count=outputSizes[name]/sizeof(__half);
            const auto* half=reinterpret_cast<const __half*>(host->second);
            auto& converted=fp16OutputScratch[name];converted.resize(count);
            for(size_t i=0;i<count;++i)converted[i]=__half2float(half[i]);
            detections=postProcess(converted.data(),name,&lastNmsTime);
        }
        else if(outputTypes[name]==nvinfer1::DataType::kFLOAT)
            detections=postProcess(reinterpret_cast<const float*>(host->second),name,&lastNmsTime);
    }
    float preprocessMs=0,inferenceMs=0,copyMs=0;
    const cudaError_t preprocessTiming = cudaEventElapsedTime(&preprocessMs,preprocessStartEvent,inferenceStartEvent);
    traceCudaError("detect:elapsed preprocess");
    const cudaError_t inferenceTiming = cudaEventElapsedTime(&inferenceMs,inferenceStartEvent,inferenceCompleteEvent);
    traceCudaError("detect:elapsed inference");
    const cudaError_t copyTiming = cudaEventElapsedTime(&copyMs,inferenceCompleteEvent,copyCompleteEvent);
    traceCudaError("detect:elapsed copy");
    // Telemetry only: surface a persistent timing-query failure once, never throw.
    static std::atomic<bool> timingFailureLogged{false};
    if (config.verbose
        && (preprocessTiming != cudaSuccess || inferenceTiming != cudaSuccess || copyTiming != cudaSuccess)
        && !timingFailureLogged.exchange(true, std::memory_order_relaxed))
        std::cerr << "[Detector] timing query failed: preprocess=" << cudaGetErrorString(preprocessTiming)
            << " inference=" << cudaGetErrorString(inferenceTiming)
            << " copy=" << cudaGetErrorString(copyTiming) << std::endl;
    lastPreprocessTime=std::chrono::duration<double,std::milli>(preprocessMs);
    lastInferenceTime=std::chrono::duration<double,std::milli>(inferenceMs);
    lastCopyTime=std::chrono::duration<double,std::milli>(copyMs);
    lastPostprocessTime=std::chrono::steady_clock::now()-postStarted;
    traceCudaError("detect:end");
    return detections;
}

void TrtDetector::inferenceThread()
{
    struct ModelSlot
    {
        std::unique_ptr<TrtDetector> detector;
        std::string fingerprint;
        std::string error;
        std::chrono::steady_clock::time_point attemptedAt{};
    };
    std::unordered_map<int,ModelSlot> models;
    auto infer=[&](int nodeKey,const NodeGraph::FrameStream& packet,const NodeGraph::Node& settings)->NodeGraph::DetectionStream {
        try
        {
            if(NodeGraph::textParameter(settings,"backend")!="TRT")throw std::runtime_error("This build supports TensorRT inference only.");
            const std::string path=NodeVision::resolveModelPath(settings);
            if(path.empty())throw std::runtime_error("Select a model for this Inference node.");
            const std::string fingerprint=path+"|"+std::to_string(packet->width)+"x"+std::to_string(packet->height)+"|"+
                std::to_string(NodeGraph::parameter(settings,"fixed_input_size"))+"|"+
                std::to_string(NodeGraph::parameter(settings,"use_cuda_graph"))+"|"+std::to_string(NodeGraph::parameter(settings,"use_pinned_memory"))+"|"+
                std::to_string(NodeGraph::parameter(settings,"export_enable_fp16"))+"|"+std::to_string(NodeGraph::parameter(settings,"export_enable_fp8"))+"|"+
                std::to_string(NodeGraph::parameter(settings,"trt_profile_min_size"))+"|"+std::to_string(NodeGraph::parameter(settings,"trt_profile_opt_size"))+"|"+
                std::to_string(NodeGraph::parameter(settings,"trt_profile_max_size"))+"|"+
                std::to_string(buildOptions(settings,packet->width,packet->height).optimizationLevel);
            auto& slot=models[nodeKey];const auto now=std::chrono::steady_clock::now();
            if(slot.fingerprint!=fingerprint||!slot.detector||!slot.detector->isInitialized())
            {
                if(slot.fingerprint==fingerprint&&now-slot.attemptedAt<std::chrono::seconds(2))
                {NodeVision::reportError(nodeKey,slot.error);return {};}
                slot.fingerprint=fingerprint;slot.attemptedAt=now;slot.detector.reset();
                slot.detector=std::make_unique<TrtDetector>();slot.detector->initialize(path,settings,packet->width,packet->height);
                if(!slot.detector->isInitialized())throw std::runtime_error("The selected TensorRT model could not be initialized.");
            }
            const auto detected=slot.detector->detect(packet,settings);
            auto result=std::make_shared<NodeGraph::DetectionFrame>();
            result->version=packet->version;result->generation=packet->generation;result->timestampSeconds=packet->timestampSeconds;
            result->width=packet->width;result->height=packet->height;result->fresh=true;
            result->modelName=NodeGraph::textParameter(settings,"model_path");
            result->objects.reserve(detected.size());
            for(const auto& detection:detected)result->objects.push_back({static_cast<double>(detection.box.x),static_cast<double>(detection.box.y),
                static_cast<double>(detection.box.width),static_cast<double>(detection.box.height),detection.classId,detection.confidence});
            lastPreprocessTime=slot.detector->lastPreprocessTime;lastInferenceTime=slot.detector->lastInferenceTime;
            lastCopyTime=slot.detector->lastCopyTime;lastPostprocessTime=slot.detector->lastPostprocessTime;lastNmsTime=slot.detector->lastNmsTime;
            slot.error.clear();NodeVision::reportError(nodeKey,"");return result;
        }
        catch(const std::exception& error)
        {
            const auto slot=models.find(nodeKey);if(slot!=models.end())slot->second.error=error.what();
            NodeVision::reportError(nodeKey,error.what());return {};
        }
    };
    std::uint64_t providerRevision=0;
    while(!shouldExit)
    {
        const auto revision=NodeGraph::service().revision();
        if(revision!=providerRevision)
        {
            const auto active=NodeGraph::service().providerNodes(NodeGraph::NodeKind::Inference);
            for(auto it=models.begin();it!=models.end();)
            {
                const bool keep=std::any_of(active.begin(),active.end(),[&](const NodeGraph::Node& node){return
                    node.runtimeKey==it->first&&NodeGraph::parameter(node,"enabled")!=0;});
                if(!keep)it=models.erase(it);else ++it;
            }
            providerRevision=revision;
        }
        NodeGraph::FrameStream frame;
        {
            std::unique_lock<std::mutex> lock(inferenceMutex);
            inferenceCV.wait_for(lock,std::chrono::milliseconds(50),[&]{return frameReady||shouldExit;});
            if(shouldExit)break;
            if(!frameReady)continue;
            frame=std::move(currentGraphFrame);frameReady=false;
        }
        if(!frame||detectionBuffer.isPaused()||!detectionBuffer.withCurrentGeneration(frame->generation,[]{}))continue;
        try{NodeVision::processFrame(frame,infer);}
        catch(const std::exception& error){std::cerr<<"[TRT] Vision evaluation failed: "<<error.what()<<std::endl;}
    }
}
void TrtDetector::preProcess(const cv::Mat& frame)
{
    if (frame.empty())
        return;

    void* inputBuffer = inputBindings[inputName];
    if (!inputBuffer)
        return;

    nvinfer1::Dims dims = context->getTensorShape(inputName.c_str());
    int c = 0;
    int h = 0;
    int w = 0;
    if (!tryGetPositiveDimInt(dims.d[1], &c)
        || !tryGetPositiveDimInt(dims.d[2], &h)
        || !tryGetPositiveDimInt(dims.d[3], &w))
    {
        return;
    }

    if (c != 3)
        return;

    cv::Mat bgrFrame;
    switch (frame.channels())
    {
    case 4:
        cv::cvtColor(frame, cpuBgrBuffer, cv::COLOR_BGRA2BGR);
        bgrFrame = cpuBgrBuffer;
        break;
    case 1:
        cv::cvtColor(frame, cpuBgrBuffer, cv::COLOR_GRAY2BGR);
        bgrFrame = cpuBgrBuffer;
        break;
    case 3:
        bgrFrame = frame;
        break;
    default:
        return;
    }

    // Aspect-preserved letterbox (YOLO standard, fill 114). Inverse mapping in
    // postProcess(): x_src = (x_net - padX) / scale.
    const int srcW = bgrFrame.cols, srcH = bgrFrame.rows;
    const float scale = std::min(static_cast<float>(w) / srcW, static_cast<float>(h) / srcH);
    const int newW = std::max(1, static_cast<int>(std::lround(srcW * scale)));
    const int newH = std::max(1, static_cast<int>(std::lround(srcH * scale)));
    const float padX = (static_cast<float>(w) - newW) * 0.5f;
    const float padY = (static_cast<float>(h) - newH) * 0.5f;
    letterboxScale = scale; letterboxPadX = padX; letterboxPadY = padY;
    letterboxSrcWidth = srcW; letterboxSrcHeight = srcH;
    img_scale = scale; imageScaleY = static_cast<double>(scale);

    cpuResizedBuffer.setTo(cv::Scalar(114, 114, 114));
    // Only an exact size match may bypass the letterbox: a plain copyTo into the
    // shared destination would call create(src.size()) and shrink it (320 on a
    // 640 engine), while newW/newH can equal w/h even when the source is smaller.
    if (bgrFrame.cols != w || bgrFrame.rows != h)
    {
        cv::resize(bgrFrame, cpuLetterboxTmp, cv::Size(newW, newH), 0, 0, cv::INTER_LINEAR);
        cv::Rect roi(static_cast<int>(std::lround(padX)), static_cast<int>(std::lround(padY)), newW, newH);
        roi &= cv::Rect(0, 0, w, h);
        cv::Mat dstRoi = cpuResizedBuffer(roi);
        cv::Mat srcRoi = cpuLetterboxTmp(cv::Rect(0, 0, roi.width, roi.height));
        srcRoi.copyTo(dstRoi);
    }
    else
    {
        cv::Mat dstRoi = cpuResizedBuffer(cv::Rect(0, 0, newW, newH));
        bgrFrame.copyTo(dstRoi);
    }
    cpuResizedBuffer.convertTo(cpuFloatBuffer, CV_32FC3, 1.0f / 255.0f);

    copyCpuTensorToDevice(cpuFloatBuffer, w, h, inputBuffer);
}

void TrtDetector::preProcess(const cv::cuda::GpuMat& frame)
{
    if (frame.empty())
        return;

    void* inputBuffer = inputBindings[inputName];
    if (!inputBuffer)
        return;

    nvinfer1::Dims dims = context->getTensorShape(inputName.c_str());
    int c = 0;
    int h = 0;
    int w = 0;
    if (!tryGetPositiveDimInt(dims.d[1], &c)
        || !tryGetPositiveDimInt(dims.d[2], &h)
        || !tryGetPositiveDimInt(dims.d[3], &w))
    {
        return;
    }

    if (c != 3)
        return;

    // The engine input shape is the single source of truth for the buffers the
    // preprocessing chain fills; re-align them on the launch geometry (no-op
    // when already matching) and refuse to launch instead of corrupting.
    if (gpuResizedBuffer.rows != h || gpuResizedBuffer.cols != w) gpuResizedBuffer.create(h, w, CV_8UC3);
    if (gpuFloatBuffer.rows != h || gpuFloatBuffer.cols != w) gpuFloatBuffer.create(h, w, CV_32FC3);
    if (gpuFloatBuffer.rows != h || gpuFloatBuffer.cols != w || gpuResizedBuffer.rows != h || gpuResizedBuffer.cols != w) throw std::runtime_error("Preprocess buffer geometry does not match engine input");

    cv::cuda::GpuMat bgrFrame;
    switch (frame.channels())
    {
    case 4:
        cv::cuda::cvtColor(frame, gpuFrameBuffer, cv::COLOR_BGRA2BGR, 0, cvStream);
        bgrFrame = gpuFrameBuffer;
        break;
    case 1:
        cv::cuda::cvtColor(frame, gpuFrameBuffer, cv::COLOR_GRAY2BGR, 0, cvStream);
        bgrFrame = gpuFrameBuffer;
        break;
    case 3:
        bgrFrame = frame;
        break;
    default:
        return;
    }
    traceCudaError("preprocess:cvtColor");

    // Aspect-preserved letterbox on GPU (same math as CPU path). Fused chain on
    // one stream: cvtColor -> resize -> pad(114) -> convertTo -> hwc_to_chw_norm.
    const int srcW = bgrFrame.cols, srcH = bgrFrame.rows;
    const float scale = std::min(static_cast<float>(w) / srcW, static_cast<float>(h) / srcH);
    const int newW = std::max(1, static_cast<int>(std::lround(srcW * scale)));
    const int newH = std::max(1, static_cast<int>(std::lround(srcH * scale)));
    const float padX = (static_cast<float>(w) - newW) * 0.5f;
    const float padY = (static_cast<float>(h) - newH) * 0.5f;
    letterboxScale = scale; letterboxPadX = padX; letterboxPadY = padY;
    letterboxSrcWidth = srcW; letterboxSrcHeight = srcH;
    img_scale = scale; imageScaleY = static_cast<double>(scale);

    gpuResizedBuffer.setTo(cv::Scalar(114, 114, 114), cvStream);
    traceCudaError("preprocess:setTo");
    // Only an exact size match may bypass the letterbox: a plain copyTo into the
    // shared destination would call _dst.create(src.size()) and shrink it (e.g.
    // 320 on a 640 engine, scale=2, where newW/newH already equal w/h).
    if (bgrFrame.cols != w || bgrFrame.rows != h)
    {
        cv::cuda::resize(bgrFrame, gpuLetterboxTmp, cv::Size(newW, newH), 0, 0, cv::INTER_LINEAR, cvStream);
        traceCudaError("preprocess:resize");
        cv::Rect roi(static_cast<int>(std::lround(padX)), static_cast<int>(std::lround(padY)), newW, newH);
        roi &= cv::Rect(0, 0, w, h);
        if (roi.width > 0 && roi.height > 0)
        {
            gpuLetterboxTmp(cv::Rect(0, 0, roi.width, roi.height)).copyTo(gpuResizedBuffer(roi), cvStream);
            traceCudaError("preprocess:copyToRoi");
        }
    }
    else
    {
        // Copy into an explicit, size-matched ROI: copyTo into a submatrix never
        // reallocates the destination, so gpuResizedBuffer keeps its (h,w) pitch.
        cv::cuda::GpuMat dstRoi = gpuResizedBuffer(cv::Rect(0, 0, newW, newH));
        bgrFrame.copyTo(dstRoi, cvStream);
        traceCudaError("preprocess:copyToRoi");
    }
    gpuResizedBuffer.convertTo(gpuFloatBuffer, CV_32FC3, 1.0 / 255.0, 0.0, cvStream);
    traceCudaError("preprocess:convertTo");

    // One-shot diagnostic snapshot (first GPU preprocess in this process): the
    // measured layout of every buffer involved in the kernel geometry.
    if (config.verbose
        && !preprocessGeometryLogged.exchange(true, std::memory_order_relaxed))
    {
        std::cerr << "[Detector] preprocess geometry: engine w=" << w << " h=" << h
            << " frame cols=" << frame.cols << " rows=" << frame.rows
            << " newW=" << newW << " newH=" << newH
            << " gpuFloatBuffer rows=" << gpuFloatBuffer.rows
            << " cols=" << gpuFloatBuffer.cols
            << " step=" << gpuFloatBuffer.step
            << " continuous=" << (gpuFloatBuffer.isContinuous() ? 1 : 0)
            << " gpuResizedBuffer rows=" << gpuResizedBuffer.rows
            << " cols=" << gpuResizedBuffer.cols
            << " step=" << gpuResizedBuffer.step
            << " gpuLetterboxTmp rows=" << gpuLetterboxTmp.rows
            << " cols=" << gpuLetterboxTmp.cols
            << " step=" << gpuLetterboxTmp.step
            << std::endl;
    }

    // Refuse to launch unless the source plane really is the (h,w) float3 buffer
    // the kernel indexes: cols/rows bound x/y, step must cover width*3 floats.
    // A mismatch becomes an explicit exception instead of an illegal access.
    const size_t requiredStep = static_cast<size_t>(w) * 3u * sizeof(float);
    if (gpuFloatBuffer.cols != w || gpuFloatBuffer.rows != h
        || gpuFloatBuffer.step < requiredStep || !gpuFloatBuffer.isContinuous())
    {
        std::ostringstream message;
        message << "[Detector] preprocess geometry mismatch: engine w=" << w << " h=" << h
            << " frame cols=" << frame.cols << " rows=" << frame.rows
            << " newW=" << newW << " newH=" << newH
            << " gpuFloatBuffer rows=" << gpuFloatBuffer.rows
            << " cols=" << gpuFloatBuffer.cols
            << " step=" << gpuFloatBuffer.step
            << " (required>=" << requiredStep << ")"
            << " continuous=" << std::boolalpha << gpuFloatBuffer.isContinuous()
            << " gpuResizedBuffer rows=" << gpuResizedBuffer.rows
            << " cols=" << gpuResizedBuffer.cols
            << " step=" << gpuResizedBuffer.step
            << " gpuLetterboxTmp rows=" << gpuLetterboxTmp.rows
            << " cols=" << gpuLetterboxTmp.cols
            << " step=" << gpuLetterboxTmp.step;
        throw std::runtime_error(message.str());
    }

    // cudaGetLastError() is per-thread and sticky, so swallow whatever an earlier
    // CUDA call in this thread left behind (OpenCV resize/convertTo/setTo, event
    // record) BEFORE the launch: the post-launch check then only sees this launch.
    if (config.verbose)
    {
        const cudaError_t pre = cudaGetLastError();
        if (pre != cudaSuccess)
            std::cerr << "[Detector] pre-launch stale CUDA error: " << cudaGetErrorString(pre) << std::endl;
    }

    // Verified: cols/rows are the only geometry the kernel is allowed to see.
    launch_hwc_to_chw_norm(
        gpuFloatBuffer.ptr<float>(),
        gpuFloatBuffer.step,
        reinterpret_cast<float*>(inputBuffer),
        gpuFloatBuffer.cols,
        gpuFloatBuffer.rows,
        stream);
    traceCudaError("preprocess:launch");

    if (config.verbose)
    {
        const cudaError_t post = cudaGetLastError();
        if (post != cudaSuccess)
        {
            std::cerr << "[Detector] preprocess kernel launch error: " << cudaGetErrorString(post)
                << " src=" << static_cast<const void*>(gpuFloatBuffer.ptr<float>())
                << " step=" << gpuFloatBuffer.step
                << " cols=" << gpuFloatBuffer.cols
                << " rows=" << gpuFloatBuffer.rows
                << " dst=" << (inputBuffer ? "non-null" : "nullptr")
                << " stream=" << (stream ? "non-null" : "nullptr")
                << std::endl;
            // One-shot device sync: tells a launch-argument error (sync succeeds)
            // from an execution error (sync reports it) without blocking every frame.
            static std::atomic<bool> syncErrorLogged{false};
            if (!syncErrorLogged.exchange(true, std::memory_order_relaxed))
            {
                const cudaError_t sync = cudaStreamSynchronize(stream);
                std::cerr << "[Detector] preprocess synchronous CUDA error: "
                    << cudaGetErrorString(sync) << std::endl;
            }
        }
    }
}

void TrtDetector::copyCpuTensorToDevice(const cv::Mat& bgrFloatFrame, int width, int height, void* inputBuffer)
{
    if (bgrFloatFrame.empty() || bgrFloatFrame.channels() != 3 || !inputBuffer)
        return;

    // The split below wraps this host buffer with the engine (width,height) and
    // writes c*width*height floats through cudaMemcpyAsync; a frame whose shape
    // disagrees (the old copyTo/convertTo shrink) would read past its rows.
    if (bgrFloatFrame.cols != width || bgrFloatFrame.rows != height || !bgrFloatFrame.isContinuous())
    {
        std::ostringstream message;
        message << "[Detector] CPU preprocess geometry mismatch: engine w=" << width
            << " h=" << height << " floatBuffer cols=" << bgrFloatFrame.cols
            << " rows=" << bgrFloatFrame.rows
            << " continuous=" << std::boolalpha << bgrFloatFrame.isContinuous();
        throw std::runtime_error(message.str());
    }

    const size_t channelSize = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t tensorSize = channelSize * 3;
    if (inputHostBuffer.size() != tensorSize)
        inputHostBuffer.resize(tensorSize);

    float* dst = inputHostBuffer.data();
    cv::Mat bgrToRgbPlanes[3] = {
        cv::Mat(height, width, CV_32F, dst + channelSize * 2),
        cv::Mat(height, width, CV_32F, dst + channelSize),
        cv::Mat(height, width, CV_32F, dst)
    };
    cv::split(bgrFloatFrame, bgrToRgbPlanes);

    cudaError_t err = cudaMemcpyAsync(
        inputBuffer,
        inputHostBuffer.data(),
        tensorSize * sizeof(float),
        cudaMemcpyHostToDevice,
        stream);
    if (err != cudaSuccess)
    {
        std::cerr << "[Detector] preprocess input copy failed: " << cudaGetErrorString(err) << std::endl;
    }
}

std::vector<Detection> TrtDetector::postProcess(const float* output, const std::string& outputName, std::chrono::duration<double, std::milli>* nmsTime)
{
    if (!output)
        return {};

    const auto shapeIt = outputShapes.find(outputName);
    if (shapeIt == outputShapes.end())
        return {};

    // EfficientNMS_TRT hook (optional export with nms=True): output is
    // [N,6] / [1,N,6] xyxy+conf+class, already NMSed. The CPU YOLO path below
    // decodes it directly; keep CPU NMS enabled only when the user asks
    // (nms_threshold < 1). No behaviour break for raw YOLO outputs.
    efficientNmsDetected = false;
    if (shapeIt->second.size() >= 2 && shapeIt->second.back() == 6)
        efficientNmsDetected = true;

    // Per-class confidence: postProcessYolo takes objectness*maxClassScore and
    // thresholds the winning class, i.e. one threshold applied per class.
    // max_det clamped to [20,50]: enough for dense scenes, bounded for NMS cost.
    const int rawMax = std::max(1, static_cast<int>(NodeGraph::parameter(inferenceSettings, "max_detections")));
    const int maxDet = std::clamp(rawMax, 20, 50);

    std::vector<Detection> detections;

    detections = postProcessYolo(
        output,
        shapeIt->second,
        NodeGraph::parameter(inferenceSettings,"class_count")>0?static_cast<int>(NodeGraph::parameter(inferenceSettings,"class_count")):numClasses,
        static_cast<float>(NodeGraph::parameter(inferenceSettings,"confidence_threshold")),
        static_cast<float>(NodeGraph::parameter(inferenceSettings,"nms_threshold")),
        maxDet,
        nmsTime, 1.0f // decode in NET pixels; letterbox inverse applied below
    );
    // Exact letterbox inverse: net -> source packet.
    if (letterboxScale > 1e-6f)
    {
        const float inv = 1.0f / letterboxScale;
        for (auto& detection : detections)
        {
            const float xNet = static_cast<float>(detection.box.x);
            const float yNet = static_cast<float>(detection.box.y);
            const float wNet = static_cast<float>(detection.box.width);
            const float hNet = static_cast<float>(detection.box.height);
            float x = (xNet - letterboxPadX) * inv;
            float y = (yNet - letterboxPadY) * inv;
            float w = wNet * inv;
            float h = hNet * inv;
            // Clip to source packet.
            x = std::clamp(x, 0.0f, static_cast<float>(std::max(0, letterboxSrcWidth)));
            y = std::clamp(y, 0.0f, static_cast<float>(std::max(0, letterboxSrcHeight)));
            w = std::clamp(w, 0.0f, static_cast<float>(std::max(0, letterboxSrcWidth)) - x);
            h = std::clamp(h, 0.0f, static_cast<float>(std::max(0, letterboxSrcHeight)) - y);
            detection.box.x = static_cast<int>(std::lround(x));
            detection.box.y = static_cast<int>(std::lround(y));
            detection.box.width = std::max(1, static_cast<int>(std::lround(w)));
            detection.box.height = std::max(1, static_cast<int>(std::lround(h)));
        }
        // Drop boxes fully outside (rounding may yield 1px at edge; keep those).
        detections.erase(std::remove_if(detections.begin(), detections.end(),
            [&](const Detection& d) {
                return d.box.x >= letterboxSrcWidth || d.box.y >= letterboxSrcHeight;
            }), detections.end());
    }
    return detections;
}
#endif
