/// @file main.cpp
/// @brief VAXP Disk Usage Analyzer entry point.

#include "core/i18n.hpp"
#include "enki/app/app.hpp"
#include "enki/rendering/color.hpp"
#include "ui/disk_usage_app.hpp"

#include <memory>
#include <string>

int main(int argc, char* argv[]) {
    std::string initial_dir;
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        initial_dir = argv[1];
    }

    vdu::i18n::initialize();

    enki::AppConfig config;
    config.title       = vdu::i18n::tr("Disk Usage Analyzer");
    config.app_id      = "org.vaxp.disk-usage";
    config.width       = 1140;
    config.height      = 750;
    config.enable_csd  = true;
    config.enable_blur = true;
    config.clear_color = enki::Colors::Transparent;

    return enki::runApp(std::make_shared<vdu::DiskUsageApp>(std::move(initial_dir)), config);
}

