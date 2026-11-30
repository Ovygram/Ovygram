#pragma once

#include "settings/settings_type.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

[[nodiscard]] Type PluginsId();
[[nodiscard]] bool IsPluginsSection(const Type &type);
void ShowPluginSettings(not_null<Window::SessionController*> controller,
	const QString &installationId, const QString &field);

} // namespace Settings
