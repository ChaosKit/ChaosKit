#ifndef CHAOSKIT_UI_CHAOSKIT_QMLTYPES_H
#define CHAOSKIT_UI_CHAOSKIT_QMLTYPES_H

#include <QtQmlIntegration/qqmlintegration.h>
#include "ui/SystemView.h"
#include "ui/Utilities.h"

namespace chaoskit::ui {

struct SystemViewForeign {
  Q_GADGET
  QML_FOREIGN(chaoskit::ui::SystemView)
  QML_NAMED_ELEMENT(SystemView)
};

struct UtilitiesForeign {
  Q_GADGET
  QML_FOREIGN(chaoskit::ui::Utilities)
  QML_NAMED_ELEMENT(Utilities)
  QML_SINGLETON
};

}  // namespace chaoskit::ui

#endif  // CHAOSKIT_UI_CHAOSKIT_QMLTYPES_H
