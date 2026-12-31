#pragma once

#include <QWidget>

#include <filesystem>

namespace scadagent::qt {

QWidget *makeWaves(const std::filesystem::path& root, QWidget *parent = nullptr);

}  // namespace scadagent::qt
