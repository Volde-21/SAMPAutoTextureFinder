#pragma once
#include <string>

namespace satf::logger {

// Membuka file log (dipanggil sekali dari bootstrap thread). Thread-safe.
void Init(const std::string& filePath);

// Menutup file log. Thread-safe.
void Shutdown();

// Menulis satu baris log berformat printf. Thread-safe, aman dipanggil dari thread mana pun.
void Write(const char* fmt, ...);

} // namespace satf::logger

#define SATF_LOG(...) ::satf::logger::Write(__VA_ARGS__)
