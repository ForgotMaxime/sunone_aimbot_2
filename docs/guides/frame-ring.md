# Latest-only frame ring (capture publish path)

`AIMBOT_LATEST_FRAME_RING=ON` publishes a captured CPU frame through
`LatestFrameRing` instead of the legacy `deque<cv::Mat>` + `frameMutex` pair.
**The flag is OFF by default.** ON requires a measurement on a CPU capture path
(winrt, udp, virtual camera): the shipped DDA+CUDA configuration never reaches
the publish block, so enabling it by default would ship an unproven behaviour
change. Rollback/roll-forward is one configure line:
`-DAIMBOT_LATEST_FRAME_RING=OFF|ON`.

## What the ring is

- Three slots, single producer (capture thread), single consumer (latest-frame
  reader).
- A publish stores a **shallow `cv::Mat` header**: no pixel copy, no `clone()`,
  no mutex. Slot ownership is a CAS protocol (`Free â†’ Writing â†’ Ready â†’
  Reading â†’ Free`), so a header is never written while another thread copies it.
- A read copies the newest header only. The pixels stay alive through the Mat
  refcount, so a reader that keeps the header keeps valid pixels.

## Latest-only means frames are dropped on purpose

If the consumer does not take a frame before the producer publishes the next
one, the older frame is released and counted in `ring_dropped`. That is the
policy, not a bug: the queue depth is always 0 or 1, and the consumer never sees
a backlog of stale frames. What this changes:

- **Changed**: an unread frame is discarded; `deque`-style backlog is gone;
  consumers always get the freshest frame.
- **Not changed**: pixel content, capture rate/format, D3D11 to CUDA interop, the
  preprocess kernel, the detector path. A reader that holds a header keeps its
  pixels even after newer publishes.

## What the default configuration actually does (measured 2026-12-14)

With `capture_method=duplication_api` and `capture_use_cuda=true`, the capture
thread feeds the detector straight from the GPU (`needCpuCopyFromGpu=false`), so
the CPU publish block is never reached:

```
publish_locks=0 publish_clones=0 publish_clone_bytes=0 legacy_queue_depth_max=0
ring_published=0 ring_dropped=0 ring_depth=0 frame_age_us=9186..17663
cuda_map_failed=0
```

Both builds (ring ON and OFF) report the same zeros: for this configuration the
ring is inert. It matters for CPU capture methods (winrt, udp, virtual camera)
and any future path that materialises `sourceCpu`, where it replaces one mutex
acquisition per frame with a lock-free header swap.

`frame_age_us` is presentâ†’capture age (QPC): the 9-18 ms observed at 60 fps is
about one frame period, not a publish cost.

## Diagnostics

`[CaptureDiag]` (verbose, every 2 s) now prints `publish_locks`,
`publish_clones`, `publish_clone_bytes`, `legacy_queue_depth_max`,
`ring_published`, `ring_dropped`, `ring_depth`, `frame_age_us`.
`tests/unit/frame_ring_tests.cpp` (`frame_ring_regressions` in ctest) proves
zero-copy publishes, depth â‰¤ 1, drop accounting, kept-header liveness and a
live producer/consumer pair.
