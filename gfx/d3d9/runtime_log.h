#pragma once
// Bridge logging goes to the runtime log (logcat on Android, stderr on the host).
constexpr int ANDROID_LOG_INFO = 4, ANDROID_LOG_WARN = 5, ANDROID_LOG_ERROR = 6;
extern "C" int acBridgeLog(int priority, const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));
#define NFS_RUNTIME_LOG acBridgeLog
