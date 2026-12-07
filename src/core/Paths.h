#pragma once
#include <string>

namespace satf::paths {

// Folder tempat gta_sa.exe berada (tanpa backslash di akhir).
std::string GetGameDirectory();

// Menggabungkan dua path dengan satu backslash.
std::string Join(const std::string& a, const std::string& b);

// True bila file ada.
bool FileExists(const std::string& path);

} // namespace satf::paths
