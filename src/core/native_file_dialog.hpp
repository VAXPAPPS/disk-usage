#pragma once
/// @file native_file_dialog.hpp
/// @brief Asynchronous native OS folder picker via XDG Desktop Portal (D-Bus) with zenity/kdialog fallback.

#include <functional>
#include <string>

namespace vdu {

void openFolderDialog(std::function<void(std::string)> on_done);

} // namespace vdu

