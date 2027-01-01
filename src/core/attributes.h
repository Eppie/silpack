#pragma once

// Keep one-time setup small even when the rest of a file is built for throughput.
#if defined(__clang__)
#define SILPACK_MINSIZE [[clang::minsize]]
#else
#define SILPACK_MINSIZE
#endif
