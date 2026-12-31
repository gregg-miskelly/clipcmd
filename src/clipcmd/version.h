#pragma once

// Update these values to change the version recorded in the clipcmd.exe version resource.
#define CLIPCMD_VERSION_MAJOR 1
#define CLIPCMD_VERSION_MINOR 0
#define CLIPCMD_VERSION_BUILD 0
#define CLIPCMD_VERSION_REVISION 0

#define CLIPCMD_STRINGIZE_IMPL(x) #x
#define CLIPCMD_STRINGIZE(x) CLIPCMD_STRINGIZE_IMPL(x)

#define CLIPCMD_VERSION_STRING                                                                     \
    CLIPCMD_STRINGIZE(CLIPCMD_VERSION_MAJOR) "." CLIPCMD_STRINGIZE(CLIPCMD_VERSION_MINOR) "."     \
    CLIPCMD_STRINGIZE(CLIPCMD_VERSION_BUILD) "." CLIPCMD_STRINGIZE(CLIPCMD_VERSION_REVISION)
