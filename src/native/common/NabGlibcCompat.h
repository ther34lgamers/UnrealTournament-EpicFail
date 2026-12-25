/*=============================================================================
	NabGlibcCompat.h: force-included (-include) into Linux release builds against an old-glibc sysroot (scripts/build-softdrv.sh
	with SYSROOT). Binds libm functions that got a new symbol version after the engine's glibc floor (469e: 2.14 on x86-64, 2.17 on
	ARM64) to their old version, so the module loads wherever the engine does. pow: new version in glibc 2.29.
=============================================================================*/
#pragma once
#if defined(__linux__) && !defined(__ANDROID__)
# if defined(__x86_64__)
__asm__(".symver pow,pow@GLIBC_2.2.5");
# elif defined(__i386__)
__asm__(".symver pow,pow@GLIBC_2.0");
# elif defined(__aarch64__)
__asm__(".symver pow,pow@GLIBC_2.17");
# endif
#endif
