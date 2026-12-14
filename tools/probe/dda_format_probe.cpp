// Read-only probe (2026-12-14 campaign): what format would
// IDXGIOutput5::DuplicateOutput1 hand back on this machine? It creates a
// duplication, reads the descriptor and releases it immediately; no pixels are
// read and nothing is installed.
#include <d3d11.h>
#include <dxgi1_5.h>
#include <dxgi1_6.h>
#include <cstdio>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace
{
const char* FormatName(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    default: return "other";
    }
}
} // namespace

int main()
{
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        &device, &level, &context);
    if (FAILED(hr))
    {
        std::printf("D3D11CreateDevice failed hr=0x%08X\n", static_cast<unsigned>(hr));
        return 1;
    }

    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIOutput* output = nullptr;
    device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
    dxgiDevice->GetAdapter(&adapter);
    adapter->EnumOutputs(0, &output);

    DXGI_OUTPUT_DESC outputDesc{};
    output->GetDesc(&outputDesc);
    std::printf("output0=%ls desktop=%ldx%ld\n", outputDesc.DeviceName,
        outputDesc.DesktopCoordinates.right - outputDesc.DesktopCoordinates.left,
        outputDesc.DesktopCoordinates.bottom - outputDesc.DesktopCoordinates.top);

    IDXGIOutput6* output6 = nullptr;
    if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))))
    {
        DXGI_OUTPUT_DESC1 desc1{};
        if (SUCCEEDED(output6->GetDesc1(&desc1)))
        {
            std::printf("output6 color_space=%d bits_per_color=%d max_lum=%.0f hdr10=%s\n",
                static_cast<int>(desc1.ColorSpace), static_cast<int>(desc1.BitsPerColor),
                static_cast<double>(desc1.MaxLuminance),
                desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ? "yes" : "no");
        }
        output6->Release();
    }

    IDXGIOutput5* output5 = nullptr;
    if (FAILED(output->QueryInterface(__uuidof(IDXGIOutput5), reinterpret_cast<void**>(&output5))))
    {
        std::printf("IDXGIOutput5=missing\n");
    }
    else
    {
        std::printf("IDXGIOutput5=available\n");
        DXGI_FORMAT list[] = { DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM };
        IDXGIOutputDuplication* duplication = nullptr;
        const HRESULT dupHr = output5->DuplicateOutput1(device, 0, 2, list, &duplication);
        std::printf("DuplicateOutput1(list=BGRA8,R10G10B10A2) hr=0x%08X\n", static_cast<unsigned>(dupHr));
        if (SUCCEEDED(dupHr) && duplication)
        {
            DXGI_OUTDUPL_DESC dupDesc{};
            duplication->GetDesc(&dupDesc);
            std::printf("duplicateoutput1_mode_format=%s(%d) %ux%u\n",
                FormatName(dupDesc.ModeDesc.Format), static_cast<int>(dupDesc.ModeDesc.Format),
                dupDesc.ModeDesc.Width, dupDesc.ModeDesc.Height);
            duplication->Release();
        }

        DXGI_FORMAT hdrOnly[] = { DXGI_FORMAT_R10G10B10A2_UNORM };
        duplication = nullptr;
        const HRESULT hdrHr = output5->DuplicateOutput1(device, 0, 1, hdrOnly, &duplication);
        std::printf("DuplicateOutput1(list=R10G10B10A2 only) hr=0x%08X\n", static_cast<unsigned>(hdrHr));
        if (SUCCEEDED(hdrHr) && duplication)
        {
            DXGI_OUTDUPL_DESC dupDesc{};
            duplication->GetDesc(&dupDesc);
            std::printf("duplicateoutput1_hdr_only_format=%s(%d)\n",
                FormatName(dupDesc.ModeDesc.Format), static_cast<int>(dupDesc.ModeDesc.Format));
            duplication->Release();
        }

        DXGI_FORMAT bgraOnly[] = { DXGI_FORMAT_B8G8R8A8_UNORM };
        duplication = nullptr;
        const HRESULT bgraHr = output5->DuplicateOutput1(device, 0, 1, bgraOnly, &duplication);
        std::printf("DuplicateOutput1(list=BGRA8 only) hr=0x%08X\n", static_cast<unsigned>(bgraHr));
        if (SUCCEEDED(bgraHr) && duplication)
        {
            DXGI_OUTDUPL_DESC dupDesc{};
            duplication->GetDesc(&dupDesc);
            std::printf("duplicateoutput1_bgra_only_format=%s(%d)\n",
                FormatName(dupDesc.ModeDesc.Format), static_cast<int>(dupDesc.ModeDesc.Format));
            duplication->Release();
        }
        output5->Release();
    }

    // Baseline: what does the legacy call report for the same output?
    IDXGIOutput1* output1 = nullptr;
    if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1))))
    {
        IDXGIOutputDuplication* legacy = nullptr;
        const HRESULT legacyHr = output1->DuplicateOutput(device, &legacy);
        std::printf("DuplicateOutput hr=0x%08X\n", static_cast<unsigned>(legacyHr));
        if (SUCCEEDED(legacyHr) && legacy)
        {
            DXGI_OUTDUPL_DESC dupDesc{};
            legacy->GetDesc(&dupDesc);
            std::printf("duplicateoutput_mode_format=%s(%d)\n",
                FormatName(dupDesc.ModeDesc.Format), static_cast<int>(dupDesc.ModeDesc.Format));
            legacy->Release();
        }
        output1->Release();
    }

    output->Release();
    adapter->Release();
    dxgiDevice->Release();
    context->Release();
    device->Release();
    return 0;
}
