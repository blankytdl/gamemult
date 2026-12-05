// Qt Multimedia side of voice: microphone capture and speaker playback, on their own thread, feeding the Qt-free VoiceEngine.
// Handles the default device, the saved device (by stable id), unplug / replug, no device, formats the device does not offer (converted),
// and device errors, without ever blocking the GUI thread. Device ids are the hex of QAudioDevice::id().
#pragma once
#include "models.h"
#include "../core/media/audioenhance.h"
#include "../core/media/pcmconvert.h"
#include "../core/media/voiceengine.h"
#include <QAudioSink>
#include <QAudioSource>
#include <QMediaDevices>
#include <QFile>
#include <QMutex>
#include <QObject>
#include <QTimer>
#include <memory>
namespace gl::social {
class AudioWorker : public QObject {
	Q_OBJECT
public:
	explicit AudioWorker( QObject *parent = nullptr );
	void setEngine( std::shared_ptr<media::VoiceEngine> e );             // thread-safe; nullptr = capture only feeds the level meter
	void setEnhancement( const media::EnhanceConfig &c );                // thread-safe; applied on the audio thread before the next frame (noise suppression / echo cancellation / AGC / low CPU)
	static QList<AudioDeviceInfo> inputs(); static QList<AudioDeviceInfo> outputs(); static QString idOf( const QAudioDevice &d );
public slots:
	void startCapture( const QString &micId ); void stopCapture(); void startPlayback( const QString &spkId ); void stopPlayback(); void shutdown();
signals:
	void level( float db ); void micStatus( const QString &activeName, const QString &problem ); void speakerStatus( const QString &activeName, const QString &problem ); void devicesChanged();
private slots:
	void onMic(); void pump(); void onInputsChanged(); void onOutputsChanged();
private:
	void openMic(); void closeMic(); void openSpeaker(); void closeSpeaker(); void ensureWatch(); std::shared_ptr<media::VoiceEngine> engine();
	QMutex mu_; std::shared_ptr<media::VoiceEngine> eng_; QMediaDevices *md_ = nullptr; media::EnhanceConfig enhWant_; bool enhDirty_ = false; media::AudioEnhancer enh_; QFile *dump_ = nullptr; void dumpFrame( char type, const int16_t *pcm );   // enhWant_/enhDirty_ under mu_; enh_ only on the audio thread
	QString wantedMic_, wantedSpk_, activeMic_, activeSpk_; bool micWanted_ = false, spkWanted_ = false, micFallback_ = false, spkFallback_ = false; int micRetries_ = 0, spkRetries_ = 0;
	QAudioSource *src_ = nullptr; QIODevice *io_ = nullptr; media::ToVoice toVoice_; std::vector<int16_t> acc_; int levelTick_ = 0;
	QAudioSink *sink_ = nullptr; QIODevice *out_ = nullptr; media::FromVoice fromVoice_; QTimer *pumpT_ = nullptr; int bytesPerMs_ = 0; QByteArray pend_;
};
}
