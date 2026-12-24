#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// The Start page's panel, there while no document is open.
inline const QString kStartPanel = QStringLiteral("start");
// A document's panel id names what it shows, behind one of these.
inline const QString kScenePanelPrefix = QStringLiteral("scene:");
inline const QString kTextPanelPrefix = QStringLiteral("text:");

// Arrangements of the docked panels as QFlexDock writes them (JSON), and the
// documents in them. The tool panels are the same few in every project; the
// documents come and go, so an arrangement is seldom of the ones open now.
namespace PhDockArrangement {

bool isDocument(const QString &panel);

// `arrangement` with a place for each of the documents `open`, or for the
// Start page when there are none: those it does not place go as tabs where it
// has the others, or the Start page. `front` is in front of its tabs, unless
// a tool panel is. One with no such place is returned without them.
QByteArray withDocuments(const QByteArray &arrangement, const QStringList &open,
                         const QString &front = {});

// `arrangement` for any project: the Start page where the documents were.
QByteArray withoutDocuments(const QByteArray &arrangement);

} // namespace PhDockArrangement
