// Single translation unit that compiles stb_image_write (PNG export) and
// stb_image (window-icon decode).
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
