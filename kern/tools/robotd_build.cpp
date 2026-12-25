// Which build this daemon is (tools/build_version.sh), in the program itself: what runs is what it says - the files
// beside it may already be a newer build's while an update is under way. Compiled anew with every build
// (tools/build_robotd.sh).
#ifndef KERN_BUILD_SHA
#error "tools/build_robotd.sh gives the build"
#endif
extern const char* const kBuildSha;
extern const char* const kBuildDate;
extern const int kBuildVersion;
const char* const kBuildSha = KERN_BUILD_SHA;
const char* const kBuildDate = KERN_BUILD_DATE;
const int kBuildVersion = KERN_BUILD_VERSION;
