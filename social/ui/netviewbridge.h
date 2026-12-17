// The link between the chat (which owns the shared network) and the Windows GUI's External VLAN page, which is another process:
//  - every 2 s and on every change the chat writes a read-only snapshot of the network to a fixed per-user file the GUI can find without knowing Qt's data folder;
//  - the GUI's "Open Network window" button sets a named Windows event that makes the chat show its Network window. The event carries no data and changes nothing.
// Nothing read from disk or from the event ever changes the network: approving, removing and so on only happen in the chat's own window.
#pragma once
#include "backend.h"
#include <QObject>
#include <QString>
class QTimer;
namespace gl::social {
class NetViewBridge : public QObject {
	Q_OBJECT
public:
	NetViewBridge( ChatBackend *b, QObject *parent = nullptr );
	~NetViewBridge() override;
	static QString SnapshotPath();                                           // env GL_NETVIEW_FILE, else %LOCALAPPDATA%\GameLink\net-view.json (the GUI computes the same)
	static QByteArray BuildJson( const NetworkInfo &n, qint64 nowMs );       // format version 1; see gui/netview.h for the reader
	void writeNow();
signals:
	void showNetworkRequested();
private:
	ChatBackend *b_; QTimer *tick_ = nullptr; qint64 lastWrite_ = 0; QString lastJson_; void *event_ = nullptr; void *notifier_ = nullptr;
};
}
