#pragma once

#include "app_types.h"

namespace spacepeek {

AppConfig LoadConfig();
void SaveConfig(const AppConfig& cfg);

bool IsAutoStartEnabled();
bool SetAutoStartEnabled(bool enable);

std::wstring GetStartMenuShortcutPath();
bool HasStartMenuShortcut();
bool CreateStartMenuShortcut();
bool RemoveStartMenuShortcut();

} // namespace spacepeek
