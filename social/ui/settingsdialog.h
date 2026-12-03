// Settings: profile (name, picture), where downloads are saved, cache size, screen-share quality, audio devices.
#pragma once
#include "backend.h"
#include <QDialog>
#include <QStringList>
class QLineEdit; class QPushButton; class QSpinBox; class QComboBox; class QLabel; class QProgressBar; class QCheckBox; class QListWidget;
namespace gl::social {
class SettingsDialog : public QDialog {
	Q_OBJECT
public:
	SettingsDialog( const Settings &s, QWidget *parent = nullptr, ChatBackend *backend = nullptr, QWidget *extraPanel = nullptr );   // backend (optional): live cache numbers + Clear cache
	Settings result() const;
	void showCategory( const QString &title );   // "Profile", "Downloads and chat", "Cache", "Transfers", "Overlays", "Screen share", "Voice and audio", "Manage settings"
	QStringList categories() const;
	void done( int r ) override;   // stops a running microphone test and puts the live audio choices back when the dialog is cancelled
private:
	QListWidget *cats_ = nullptr; QLineEdit *search_ = nullptr;
	void toggleMicTest(); void stopMicTest(); void applyLive(); void syncEnhanceUi(); bool testing_ = false, liveTouched_ = false; QPushButton *micTestBtn_ = nullptr; QProgressBar *meter_ = nullptr; QLabel *meterInfo_ = nullptr; QCheckBox *ns_ = nullptr, *aec_ = nullptr, *agc_ = nullptr, *low_ = nullptr, *recon_ = nullptr; QSpinBox *reconSec_ = nullptr; QComboBox *maxRes_ = nullptr, *src_ = nullptr; QCheckBox *cursor_ = nullptr, *hideNotif_ = nullptr;
	void pickFolder(); void pickPfp(); void refreshCache(); ChatBackend *b_ = nullptr; QSpinBox *bwTotal_ = nullptr, *bwPerFile_ = nullptr, *maxDl_ = nullptr; QLabel *cacheUse_ = nullptr, *cacheMsg_ = nullptr; QPushButton *clear_ = nullptr; Settings s_; QLineEdit *name_, *folder_; QSpinBox *cache_; QComboBox *res_, *fps_, *mic_, *spk_; QLabel *pfp_; QString pfpPath_;
};
}
