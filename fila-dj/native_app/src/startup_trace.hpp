#pragma once
#include <cstdlib>
#include <fstream>
#include <mutex>

// Opt-in diagnostic trace used only by the headless Windows startup test.
// Flush each milestone so a hung process cannot conceal its last completed step.
inline void phantomStartupTrace(const char* stage) {
    const char* path=std::getenv("PHANTOM_STARTUP_TRACE");
    if(!path || !*path)return;
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    std::ofstream log(path,std::ios::app);
    if(log)log<<stage<<std::endl;
}
struct PhantomStartupTraceEnd {
    const char* stage;
    ~PhantomStartupTraceEnd(){phantomStartupTrace(stage);}
};
