#include "core/Log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace satf::logger {

namespace {
std::mutex g_mutex;
FILE*      g_file = nullptr;
} // namespace

void Init(const std::string& filePath)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr)
        return;
    g_file = std::fopen(filePath.c_str(), "w");
}

void Shutdown()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr)
    {
        std::fflush(g_file);
        std::fclose(g_file);
        g_file = nullptr;
    }
}

void Write(const char* fmt, ...)
{
    char message[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);

    char line[1100];
    std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s\n",
                  static_cast<unsigned>(st.wHour), static_cast<unsigned>(st.wMinute),
                  static_cast<unsigned>(st.wSecond), static_cast<unsigned>(st.wMilliseconds), message);

    OutputDebugStringA("[SATF] ");
    OutputDebugStringA(line);

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != nullptr)
    {
        std::fputs(line, g_file);
        std::fflush(g_file);
    }
}

} // namespace satf::logger
