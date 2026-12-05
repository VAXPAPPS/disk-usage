#pragma once
/// @file disk_usage_app.hpp
/// @brief VAXP Disk Usage Analyzer — Sovereign ENKI reactive storage analyzer root widget.

#include "enki/tree/widget.hpp"
#include "enki/state/state.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace vdu {

class DiskUsageApp : public enki::StatefulWidget {
public:
    std::string initial_dir;

    explicit DiskUsageApp(std::string dir = "")
        : StatefulWidget(enki::Key::string("vdu_root")),
          initial_dir(std::move(dir)) {}

    [[nodiscard]] std::unique_ptr<enki::State> createState() override;
    [[nodiscard]] std::string_view typeName() const override { return "DiskUsageApp"; }
};

} // namespace vdu

