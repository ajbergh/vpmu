#include "spike_extract_win.hpp"

#include <algorithm>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

namespace spike3::extract::win {

std::filesystem::path extended_path(const std::filesystem::path& path)
{
   const auto absolute = std::filesystem::absolute(path);
#ifdef _WIN32
   const auto text = absolute.wstring();
   if (text.rfind(L"\\\\?\\", 0) == 0) return absolute;
   if (text.rfind(L"\\\\", 0) == 0) return std::filesystem::path(L"\\\\?\\UNC\\" + text.substr(2));
   return std::filesystem::path(L"\\\\?\\" + text);
#else
   return absolute;
#endif
}

std::string strip_extended_prefix(std::string path)
{
   for (;;) {
      if (path.rfind("\\\\?\\UNC\\", 0) == 0) {
         path = "\\\\" + path.substr(8);
      } else if (path.rfind("\\\\?\\", 0) == 0) {
         path = path.substr(4);
      } else {
         return path;
      }
   }
}

#ifdef _WIN32
namespace {

struct ReparseMountPointBuffer {
   ULONG ReparseTag;
   USHORT ReparseDataLength;
   USHORT Reserved;
   USHORT SubstituteNameOffset;
   USHORT SubstituteNameLength;
   USHORT PrintNameOffset;
   USHORT PrintNameLength;
   WCHAR PathBuffer[1];
};

std::wstring win_extended(const std::filesystem::path& path)
{
   auto abs = std::filesystem::absolute(path).lexically_normal().wstring();
   for (auto& c : abs) if (c == L'/') c = L'\\';
   if (abs.rfind(L"\\\\?\\", 0) == 0) return abs;
   if (abs.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + abs.substr(2);
   return L"\\\\?\\" + abs;
}

std::wstring win_plain(const std::filesystem::path& path)
{
   auto text = extended_path(path).wstring();
   if (text.rfind(L"\\\\?\\UNC\\", 0) == 0) text = L"\\\\" + text.substr(8);
   else if (text.rfind(L"\\\\?\\", 0) == 0) text = text.substr(4);
   return text;
}

} // namespace
#endif

bool junction_target(const std::filesystem::path& path, std::filesystem::path& target)
{
#ifdef _WIN32
   const auto wide = win_extended(path);
   const DWORD attrs = GetFileAttributesW(wide.c_str());
   if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_REPARSE_POINT))
      return false;
   HANDLE h = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
   if (h == INVALID_HANDLE_VALUE) return false;
   std::vector<std::uint8_t> buffer(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
   DWORD returned = 0;
   const bool ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0,
                                   buffer.data(), static_cast<DWORD>(buffer.size()), &returned, nullptr) != 0;
   CloseHandle(h);
   if (!ok || returned < 8) return false;
   const auto* header = reinterpret_cast<const ReparseMountPointBuffer*>(buffer.data());
   if (header->ReparseTag != IO_REPARSE_TAG_MOUNT_POINT) return false;
   const std::wstring substitute(header->PathBuffer + header->SubstituteNameOffset / sizeof(wchar_t),
                                 header->SubstituteNameLength / sizeof(wchar_t));
   std::wstring plain = substitute;
   if (plain.rfind(L"\\??\\", 0) == 0) plain = plain.substr(4);
   if (plain.rfind(L"\\\\?\\", 0) == 0) plain = plain.substr(4);
   target = std::filesystem::path(plain);
   return true;
#else
   (void)path; (void)target;
   return false;
#endif
}

bool create_junction(const std::filesystem::path& path, const std::filesystem::path& target)
{
#ifdef _WIN32
   const auto link = win_extended(path);
   const auto raw_target = win_plain(target);
   CreateDirectoryW(link.c_str(), nullptr);
   HANDLE h = CreateFileW(link.c_str(), GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
   if (h == INVALID_HANDLE_VALUE) return false;
   const std::wstring substitute = L"\\??\\" + raw_target;
   const std::wstring print = raw_target;
   const std::size_t bytes = 16 + substitute.size() * 2 + 2 + print.size() * 2 + 2;
   if (bytes > MAXIMUM_REPARSE_DATA_BUFFER_SIZE) { CloseHandle(h); return false; }
   std::vector<std::uint8_t> buffer(bytes, 0);
   auto* header = reinterpret_cast<ReparseMountPointBuffer*>(buffer.data());
   header->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
   header->ReparseDataLength = static_cast<USHORT>(bytes - 8);
   header->SubstituteNameOffset = 0;
   header->SubstituteNameLength = static_cast<USHORT>(substitute.size() * 2);
   header->PrintNameOffset = static_cast<USHORT>(substitute.size() * 2 + 2);
   header->PrintNameLength = static_cast<USHORT>(print.size() * 2);
   wchar_t* out = reinterpret_cast<wchar_t*>(buffer.data() + 16);
   std::memcpy(out, substitute.c_str(), substitute.size() * 2);
   out[substitute.size()] = L'\0';
   std::memcpy(out + substitute.size() + 1, print.c_str(), print.size() * 2);
   out[substitute.size() + 1 + print.size()] = L'\0';
   DWORD returned = 0;
   const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buffer.data(),
                                   static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr) != 0;
   CloseHandle(h);
   if (!ok) {
      RemoveDirectoryW(link.c_str());
      return false;
   }
   return true;
#else
   (void)path; (void)target;
   return false;
#endif
}

bool remove_link_path(const std::filesystem::path& path)
{
#ifdef _WIN32
   const auto wide = win_extended(path);
   const DWORD attrs = GetFileAttributesW(wide.c_str());
   if (attrs == INVALID_FILE_ATTRIBUTES) return false;
   if (attrs & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryW(wide.c_str()) != 0;
   return DeleteFileW(wide.c_str()) != 0;
#else
   std::error_code ec;
   return std::filesystem::remove(path, ec);
#endif
}

Result materialize_links(const std::filesystem::path&, bool)
{
   return Result::success();
}

Result relink_kiki_root(const std::filesystem::path& root,
                        const std::filesystem::path& old_root,
                        const std::filesystem::path& new_root)
{
#ifdef _WIN32
   const std::string old_text = strip_extended_prefix(std::filesystem::absolute(old_root).string());
   const std::string new_text = strip_extended_prefix(std::filesystem::absolute(new_root).string());
   const std::string old_parent = std::filesystem::path(old_text).parent_path().string();
   std::string old_physical;
   std::error_code ec;
   auto parent_canon = std::filesystem::weakly_canonical(old_parent, ec);
   if (!ec) old_physical = (parent_canon / std::filesystem::path(old_text).filename()).string();
   const std::string old_lower = [&] { auto s = old_text; std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); }); return s; }();
   const std::string oldp_lower = [&] { auto s = old_physical; std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); }); return s; }();
   auto case_lower = [](std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); }); return s; };
   int relinked = 0;
   std::vector<std::filesystem::path> junctions;
   std::error_code walk_ec;
   for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, walk_ec);
        !walk_ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
      std::filesystem::path target;
      if (junction_target(it->path(), target)) {
         junctions.push_back(it->path());
         it.disable_recursion_pending();
      }
   }
   for (const auto& path : junctions) {
      std::filesystem::path target;
      if (!junction_target(path, target)) continue;
      const std::string target_text = strip_extended_prefix(std::filesystem::absolute(target).string());
      const std::string lower_target = case_lower(target_text);
      std::string suffix;
      if (lower_target == old_lower) suffix = "";
      else if (lower_target.rfind(old_lower + "\\", 0) == 0) suffix = target_text.substr(old_text.size());
      else if (!old_physical.empty() && lower_target == oldp_lower) suffix = "";
      else if (!old_physical.empty() && lower_target.rfind(oldp_lower + "\\", 0) == 0)
         suffix = target_text.substr(old_physical.size());
      else continue;
      const auto replacement = path.parent_path() / (path.filename().string() + ".kiki-relink");
      remove_link_path(replacement);
      if (!create_junction(replacement, std::filesystem::path(new_text + suffix))) continue;
      const auto original = path.parent_path() / (path.filename().string() + ".kiki-relink-original");
      remove_link_path(original);
      std::error_code ec2;
      std::filesystem::rename(path, original, ec2);
      if (!ec2) {
         std::filesystem::rename(replacement, path, ec2);
         if (!ec2) {
            remove_link_path(original);
            ++relinked;
         } else {
            std::filesystem::rename(original, path, ec2);
            remove_link_path(replacement);
         }
      } else {
         remove_link_path(replacement);
      }
   }
   (void)relinked;
   return Result::success();
#else
   (void)root; (void)old_root; (void)new_root;
   return Result::success();
#endif
}

} // namespace spike3::extract::win
