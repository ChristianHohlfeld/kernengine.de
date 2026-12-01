// Test-only crash reporting; no production solver or assertion changes.
#include <cstdio>
#include "box3d/base.h"
namespace {
int print_assertion(const char* condition,const char* file,int line) {
  std::fprintf(stderr,"BOX3D ASSERTION: %s, %s:%d\n",condition,file,line);
  std::fflush(stderr);
  return 1; // keep the stock fatal debugger break
}
void print_log(const char* message) {
  std::fprintf(stderr,"BOX3D: %s\n",message);
  std::fflush(stderr);
}
struct Diagnostics {
  Diagnostics() {
    // Preserve the last test name and assertion even when a native trap
    // terminates CI before buffered stdout is normally flushed.
    std::setvbuf(stdout,nullptr,_IOLBF,0);
    b3SetAssertFcn(print_assertion);
    b3SetLogFcn(print_log);
  }
} diagnostics;
}
