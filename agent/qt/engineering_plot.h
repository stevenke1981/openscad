#pragma once
#include "agent.h"
#include <QGraphicsView>
#include <QResizeEvent>

namespace scadagent::qt {
class EngineeringPlot final : public QGraphicsView
{
public:
  explicit EngineeringPlot(QWidget *parent);
  bool showResult(const Json& result);

protected:
  void resizeEvent(QResizeEvent *event) override;
};
}  // namespace scadagent::qt
