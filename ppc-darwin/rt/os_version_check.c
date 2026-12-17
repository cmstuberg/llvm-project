// Runtime support for __builtin_available / @available on Mac OS X 10.4-10.5
// PowerPC, where compiler-rt is not built yet. Same entry points as
// compiler-rt's builtins/os_version_check.c.
//
// Part of the revived Darwin PowerPC toolchain. Apache-2.0 WITH LLVM-exception.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

static int32_t GlobalMajor = -1, GlobalMinor, GlobalSubminor;

// kern.osrelease is the Darwin version ("9.8.0"). Darwin N.M is Mac OS X
// 10.(N-4).M for the releases that ran on PowerPC (Darwin 8 and 9).
static void readSystemVersion(void) {
  char Release[32];
  size_t Len = sizeof(Release);
  int Mib[2] = {CTL_KERN, KERN_OSRELEASE};
  GlobalMajor = 10;
  GlobalMinor = 0;
  GlobalSubminor = 0;
  if (sysctl(Mib, 2, Release, &Len, NULL, 0) != 0)
    return;
  Release[sizeof(Release) - 1] = 0;
  char *End;
  long Darwin = strtol(Release, &End, 10);
  long Minor = (*End == '.') ? strtol(End + 1, NULL, 10) : 0;
  if (Darwin >= 20) { // macOS 11 and later
    GlobalMajor = (int32_t)(Darwin - 9);
    GlobalMinor = (int32_t)Minor;
  } else if (Darwin >= 4) {
    GlobalMinor = (int32_t)(Darwin - 4);
    GlobalSubminor = (int32_t)Minor;
  }
}

static int compareVersion(uint32_t Major, uint32_t Minor, uint32_t Subminor) {
  if (GlobalMajor < 0)
    readSystemVersion();
  if ((int32_t)Major != GlobalMajor)
    return GlobalMajor > (int32_t)Major;
  if ((int32_t)Minor != GlobalMinor)
    return GlobalMinor > (int32_t)Minor;
  return GlobalSubminor >= (int32_t)Subminor;
}

// Older entry point (clang < 13).
int32_t __isOSVersionAtLeast(int32_t Major, int32_t Minor, int32_t Subminor) {
  return compareVersion((uint32_t)Major, (uint32_t)Minor, (uint32_t)Subminor);
}

#define PLATFORM_MACOS 1

int32_t __isPlatformVersionAtLeast(uint32_t Platform, uint32_t Major,
                                   uint32_t Minor, uint32_t Subminor) {
  if (Platform != PLATFORM_MACOS)
    return 0;
  return compareVersion(Major, Minor, Subminor);
}
