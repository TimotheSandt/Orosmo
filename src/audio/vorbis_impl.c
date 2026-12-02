/* stb_vorbis (public domain or MIT) : miniaudio does not read Ogg Vorbis. vcpkg installs it as .c, Debian as .h. */
#define STB_VORBIS_NO_PUSHDATA_API
#if __has_include(<stb_vorbis.c>)
#include <stb_vorbis.c>
#else
#include <stb_vorbis.h>
#endif
