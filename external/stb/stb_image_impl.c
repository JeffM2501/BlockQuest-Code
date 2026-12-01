// Single translation unit for stb_image (vendored, warnings off: see premake/deps.lua).
// PNG only: the engine has no other image formats.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
