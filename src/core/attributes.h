#pragma once

// Keep one-time setup small even when the rest of a file is built for throughput.
#if defined(__clang__)
#define SILPACK_MINSIZE [[clang::minsize]]
#else
#define SILPACK_MINSIZE
#endif

// Apple Clang's machine outliner leaves functions with explicit placement intact.
// Keep frequently executed arithmetic in the normal code section as one unit.
#if defined(SILPACK_OUTLINE) && defined(__APPLE__) && defined(__clang__)
#define SILPACK_HOT_PATH __attribute__((section("__TEXT,__text")))
#else
#define SILPACK_HOT_PATH
#endif
