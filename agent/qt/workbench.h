#pragma once

#include <QWidget>

#include <filesystem>

namespace scadagent::qt {

QWidget *makeWorkbench(std::filesystem::path root, QWidget *parent = nullptr);

}  // namespace scadagent::qt
