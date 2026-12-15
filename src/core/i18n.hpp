#pragma once
/// @file i18n.hpp
/// @brief Localization & RTL directionality bridge for VAXP Disk Usage Analyzer,
///        backed by `enki::I18n` (.po / .mo catalogs and live OS locale watching).

#include "enki/i18n/i18n.hpp"
#include "enki/widgets/text.hpp"

#include <string>
#include <string_view>

namespace vdu::i18n {

inline constexpr std::string_view kDomain = "disk-usage";

/// Initializes localization catalogs (.po/.mo) and configures fallback locale.
/// Note: `enki::App::create()` automatically starts `enki::I18n::startWatching()`
/// and `App::run()` automatically polls pending OS locale changes every frame.
inline void initialize() {
    enki::I18n::setFallbackLocale(enki::Locale("en", "US"));
    enki::I18n::loadDirectory("/usr/share/disk-usage/locales", kDomain);
    enki::I18n::loadDirectory("/usr/local/share/disk-usage/locales", kDomain);
    enki::I18n::loadDirectory("locales", kDomain);
    enki::I18n::loadDirectory("../locales", kDomain);
    enki::I18n::bindTextDomain(kDomain, "locales");
    enki::I18n::setMode(enki::LocaleMode::System);
}

[[nodiscard]] inline bool is_rtl() {
    return enki::I18n::isRTL();
}

[[nodiscard]] inline enki::TextDirection text_direction() {
    return enki::I18n::textDirection();
}

[[nodiscard]] inline std::string current_tag() {
    return enki::I18n::currentLocale().to_string();
}

[[nodiscard]] inline std::string tr(std::string_view key,
                                    const enki::TranslationArgs& args = {}) {
    return enki::I18n::translate(key, args);
}

[[nodiscard]] inline std::string tr_plural(std::string_view key,
                                           int64_t count,
                                           const enki::TranslationArgs& args = {}) {
    return enki::I18n::translatePlural(key, count, args);
}

} // namespace vdu::i18n

