#include "path-helpers.hpp"
#include "obs-module-helper.hpp"
#include "obs.hpp"

#include <filesystem>
#include <obs-frontend-api.h>
#include <QDateTime>
#include <QFile>
#include <QStandardPaths>
#include <util/config-file.h>

namespace advss {

std::string GetDataFilePath(const std::string &file)
{
	std::string root_path = obs_get_module_data_path(obs_current_module());
	if (!root_path.empty()) {
		return root_path + "/" + file;
	}
	return "";
}

QString GetDefaultSettingsSaveLocation()
{
	QString desktopPath = QStandardPaths::writableLocation(
		QStandardPaths::DesktopLocation);

	auto scName = obs_frontend_get_current_scene_collection();
	QString sceneCollectionName(scName);
	bfree(scName);

	auto timestamp = QDateTime::currentDateTime();
	auto path = desktopPath + "/adv-ss-" + sceneCollectionName + "-" +
		    timestamp.toString("yyyy.MM.dd.hh.mm.ss");

	// Check if scene collection name contains invalid path characters
	QFile file(path);
	if (file.exists()) {
		return path;
	}

	bool validPath = file.open(QIODevice::WriteOnly);
	if (validPath) {
		file.remove();
		return path;
	}

	return desktopPath + "/adv-ss-" +
	       timestamp.toString("yyyy.MM.dd.hh.mm.ss");
}

static std::filesystem::path getSceneCollectionDirectory()
{
	config_t *appConfig = obs_frontend_get_app_config();
	auto location = std::filesystem::u8path(
		config_get_string(appConfig, "Locations", "SceneCollections"));
	if (!std::filesystem::exists(location)) {
		location = std::filesystem::u8path(config_get_default_string(
			appConfig, "Locations", "SceneCollections"));
	}
	return location / "obs-studio" / "basic" / "scenes";
}

std::string GetCurrentSceneCollectionFilePath()
{
	const char *fileName = config_get_string(
		obs_frontend_get_user_config(), "Basic", "SceneCollectionFile");
	if (!fileName || !*fileName) {
		return "";
	}

	auto path = getSceneCollectionDirectory() /
		    std::filesystem::u8path(fileName);
	return path.u8string();
}

} // namespace advss
