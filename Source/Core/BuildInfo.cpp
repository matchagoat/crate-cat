#include "BuildInfo.h"
#include "BuildStamp.h" // erzeugt von Tools/build.sh (liegt in build/generated)

#ifndef DIG_VERSION_STRING
 #define DIG_VERSION_STRING "0.0.0"
#endif

namespace dig::build
{
    const char* version() { return DIG_VERSION_STRING; }
    int number() { return DIG_BUILD_NUMBER; }
    const char* time() { return DIG_BUILD_TIME; }
}
