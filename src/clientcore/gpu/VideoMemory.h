#pragma once

#include "bq/core/Types.h"

#include <string>

namespace bq::client
{
// How much video memory this process uses, as the OS's graphics driver model reports it (DXGI on
// Windows; counts what any API allocated, so Vulkan as well as Direct3D 12). `local` is the GPU's
// own memory (VRAM), `shared` is system memory the GPU reads through the bus. `budget` is how much
// the OS lets this process keep resident before it starts evicting; it moves with other apps.
struct VideoMemory
{
    bool ok = false;
    std::string adapter;
    u64 localUsed = 0, localBudget = 0;
    u64 sharedUsed = 0, sharedBudget = 0;
    u64 dedicated = 0; // the adapter's total VRAM
};

// `deviceName`: the GPU device's name (SDL_PROP_GPU_DEVICE_NAME_STRING), to pick the adapter; when
// it matches none, the adapter where this process uses the most VRAM. Takes well under a
// millisecond, but don't call it every frame.
VideoMemory queryVideoMemory(const std::string& deviceName);
} // namespace bq::client
