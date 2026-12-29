#pragma once
#include <atomic>
namespace fake {
extern std::atomic<int> failMount;      // so viele Einhaengeversuche ablehnen
extern std::atomic<int> mountDelayMs;   // Einhaengen verzoegern (Wettlauftests)
bool Mounted(wchar_t l);
size_t MountCount();
}
