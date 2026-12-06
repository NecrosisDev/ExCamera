#pragma once
#define FP_REVISION 61
#define FP_BUILD "0.4.0"

#define FP_PROFILE_VARIANT "optimized"
// The commit the build was made from, for profile reports (source_base). build.py passes it (git rev-parse HEAD,
// "-dirty" with uncommitted changes); anything compiled another way says "unknown".
#ifndef FP_SOURCE_COMMIT
#define FP_SOURCE_COMMIT "unknown"
#endif
