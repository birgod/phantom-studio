#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QVariantMap>

class QWidget;

// Generic user dialog: a native modal QDialog (centered on `parent`) that hosts
// a QML form plus native OK/Cancel buttons — the "Qt Native + QML" layer.
//
// The form opens in its implicit size, or smaller on a screen that is; the user
// can make it larger. Its root item should expose `property var result`, which
// is returned to the caller when accepted. The form may also call
// `dialog.accept()` / `dialog.reject()` (e.g. on Enter). `props` become context
// properties and `objectProps` passes live QObjects (such as a model) into the
// form.
//
// Returns the form's `result` on accept, or an empty map on cancel.
namespace PhUserDialog {

QVariantMap open(QWidget *parent, const QString &qmlUrl, const QString &title,
                 const QVariantMap &props = {},
                 const QList<QPair<QString, QObject *>> &objectProps = {});

}
