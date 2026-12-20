// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace ocim::ui::update {

/// Where the check for a new version stands.
enum class State { Idle, Checking, UpToDate, Available, Failed };

/// Asks GitHub for the latest release of OpenCiM, once, on a thread of its
/// own: the main menu's bar tells the result as soon as it is there.
void start();
State state();
/// The latest release's version ("1.0"), once known.
std::string latest();
/// The version of this build ("0.8").
std::string current();
/// Full version of the running binary, including a zero patch component.
std::string buildVersion();
std::string installedText(const std::string& language);
std::string downloadText(const std::string& language);
/// Fixed project release page; opened only after the player's click.
std::string downloadUrl();
/// The bar's text in the player's language (MAIN.$language: fr, de, es, ja,
/// otherwise English): "V0.8 up to date", "V1.0 available"...
std::string text(const std::string& language);
/// A version without its "v", "V" or "v." in front, and kept to two numbers when the rest are zeros: "v.0.8.0" gives "0.8", "V1.0" gives "1.0".
std::string clean(std::string version);
/// Below, equal to or above: -1, 0, 1, number by number.
int compare(const std::string& a, const std::string& b);

} // namespace ocim::ui::update
