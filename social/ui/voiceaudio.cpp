#include "voiceaudio.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include "../core/media/audiodsp.h"
namespace gl::social {
using media::kFrameSamples;
static media::PcmFormat ToPcm( const QAudioFormat &f ) { media::PcmFormat p; p.rate = f.sampleRate(); p.channels = f.channelCount(); switch( f.sampleFormat() ) { case QAudioFormat::UInt8: p.fmt = media::SampleFmt::U8; break; case QAudioFormat::Int32: p.fmt = media::SampleFmt::S32; break; case QAudioFormat::Float: p.fmt = media::SampleFmt::F32; break; default: p.fmt = media::SampleFmt::S16; } return p; }
static bool KnownFmt( const QAudioFormat &f ) { auto s = f.sampleFormat(); return s == QAudioFormat::UInt8 || s == QAudioFormat::Int16 || s == QAudioFormat::Int32 || s == QAudioFormat::Float; }
QString AudioWorker::idOf( const QAudioDevice &d ) { return QString::fromLatin1( d.id().toHex() ); }
static QList<AudioDeviceInfo> Convert( const QList<QAudioDevice> &l, const QAudioDevice &def ) { QList<AudioDeviceInfo> o; for( auto &d : l ) o.append( { AudioWorker::idOf( d ), d.description(), d.id() == def.id() } ); return o; }
QList<AudioDeviceInfo> AudioWorker::inputs() { return Convert( QMediaDevices::audioInputs(), QMediaDevices::defaultAudioInput() ); }
QList<AudioDeviceInfo> AudioWorker::outputs() { return Convert( QMediaDevices::audioOutputs(), QMediaDevices::defaultAudioOutput() ); }
// pick the saved device by id, then by description (older settings stored the name), else the system default
static QAudioDevice Pick( const QList<QAudioDevice> &l, const QAudioDevice &def, const QString &saved, bool &fallback ) {
	fallback = false; if( !saved.isEmpty() ) { for( auto &d : l ) if( AudioWorker::idOf( d ) == saved ) return d; for( auto &d : l ) if( d.description() == saved ) return d; fallback = true; }
	return def.isNull() && !l.isEmpty() ? l.first() : def;
}
AudioWorker::AudioWorker( QObject *p ) : QObject( p ) { pumpT_ = new QTimer( this ); pumpT_->setInterval( 10 ); connect( pumpT_, &QTimer::timeout, this, &AudioWorker::pump ); }
void AudioWorker::setEngine( std::shared_ptr<media::VoiceEngine> e ) { QMutexLocker l( &mu_ ); eng_ = std::move( e ); if( eng_ ) eng_->SetLowCpu( enhWant_.lowCpu ); }
std::shared_ptr<media::VoiceEngine> AudioWorker::engine() { QMutexLocker l( &mu_ ); return eng_; }
// Debug aid for tuning the enhancement on real devices: with the environment variable GL_AUDIO_DUMP=<folder> set, every reference frame (type 1), raw microphone frame (type 2) and
// processed microphone frame (type 3) is appended to <folder>/audio-<time>.glad in the exact order the worker handled them, so tools/audioenhance_tune can replay a call offline.
// THIS WRITES WHAT YOU SAY AND HEAR TO DISK. It is off unless the variable is set, and the file is never uploaded or referenced anywhere else. Header: "GLAD1\n", then records of
// 1 byte type + 960 little-endian int16 samples.
void AudioWorker::dumpFrame( char type, const int16_t *pcm ) {
	static const QString dir = qEnvironmentVariable( "GL_AUDIO_DUMP" ); if ( dir.isEmpty() ) return;
	if ( !dump_ ) { QDir().mkpath( dir ); dump_ = new QFile( dir + "/audio-" + QDateTime::currentDateTime().toString( "yyyyMMdd-HHmmss" ) + ".glad", this ); if ( !dump_->open( QIODevice::WriteOnly ) ) { delete dump_; dump_ = nullptr; return; } dump_->write( "GLAD1\n", 6 ); }
	dump_->write( &type, 1 ); dump_->write( reinterpret_cast<const char *>( pcm ), (qint64)kFrameSamples * 2 );   // x86 and ARM Windows are little-endian
}
void AudioWorker::setEnhancement( const media::EnhanceConfig &c ) { QMutexLocker l( &mu_ ); enhWant_ = c; enhDirty_ = true; if( eng_ ) eng_->SetLowCpu( c.lowCpu ); }
void AudioWorker::ensureWatch() { if( md_ ) return; md_ = new QMediaDevices( this ); connect( md_, &QMediaDevices::audioInputsChanged, this, &AudioWorker::onInputsChanged ); connect( md_, &QMediaDevices::audioOutputsChanged, this, &AudioWorker::onOutputsChanged ); }
void AudioWorker::startCapture( const QString &id ) { ensureWatch(); wantedMic_ = id; micWanted_ = true; micRetries_ = 0; openMic(); }
void AudioWorker::stopCapture() { micWanted_ = false; closeMic(); activeMic_.clear(); }
void AudioWorker::startPlayback( const QString &id ) { ensureWatch(); wantedSpk_ = id; spkWanted_ = true; spkRetries_ = 0; openSpeaker(); }
void AudioWorker::stopPlayback() { spkWanted_ = false; closeSpeaker(); activeSpk_.clear(); }
void AudioWorker::shutdown() { stopCapture(); stopPlayback(); }
void AudioWorker::closeMic() { if( src_ ) { src_->disconnect( this ); if( io_ ) io_->disconnect( this ); src_->stop(); delete src_; src_ = nullptr; io_ = nullptr; } acc_.clear(); toVoice_.Reset(); }
void AudioWorker::openMic() {
	closeMic(); enh_.Reset(); if( !micWanted_ ) return; bool fb = false; QAudioDevice d = Pick( QMediaDevices::audioInputs(), QMediaDevices::defaultAudioInput(), wantedMic_, fb );
	if( d.isNull() ) { activeMic_.clear(); emit micStatus( QString(), "No microphone found." ); return; }
	QAudioFormat f; f.setSampleRate( 48000 ); f.setChannelCount( 1 ); f.setSampleFormat( QAudioFormat::Int16 ); if( !d.isFormatSupported( f ) ) f = d.preferredFormat();
	media::PcmFormat pf = ToPcm( f ); if( !KnownFmt( f ) || !toVoice_.Init( pf ) ) { activeMic_.clear(); emit micStatus( d.description(), "This microphone's audio format is not supported." ); return; }
	src_ = new QAudioSource( d, f, this ); io_ = src_->start(); if( !io_ ) { closeMic(); activeMic_.clear(); emit micStatus( d.description(), "The microphone could not be opened (is another program using it, or is access blocked in Windows privacy settings?)." ); return; }
	connect( io_, &QIODevice::readyRead, this, &AudioWorker::onMic );
	connect( src_, &QAudioSource::stateChanged, this, [this, name = d.description()]( QAudio::State s ) { if( s == QAudio::StoppedState && src_ && src_->error() != QAudio::NoError ) {   // device vanished or failed
		emit micStatus( name, "The microphone stopped working." ); if( micRetries_++ < 3 ) QTimer::singleShot( 1000, this, [this] { openMic(); } ); } } );
	micFallback_ = fb; activeMic_ = d.description(); emit micStatus( activeMic_, fb ? "The selected microphone is not available; using " + activeMic_ + "." : QString() );
}
void AudioWorker::onMic() {
	if( !io_ ) return; QByteArray b = io_->readAll(); if( b.isEmpty() ) return; toVoice_.Feed( (const uint8_t *)b.constData(), (size_t)b.size(), acc_ );
	if( acc_.size() > size_t( kFrameSamples ) * 12 ) acc_.erase( acc_.begin(), acc_.end() - kFrameSamples * 4 );   // bounded: never let a stalled consumer grow memory
	auto e = engine(); size_t off = 0; { QMutexLocker l( &mu_ ); if( enhDirty_ ) { enh_.Configure( enhWant_ ); enhDirty_ = false; } }
	while( acc_.size() - off >= (size_t)kFrameSamples ) { int16_t *fr = acc_.data() + off; dumpFrame( 2, fr ); enh_.Process( fr ); dumpFrame( 3, fr ); if( ++levelTick_ % 2 == 0 ) emit level( media::RmsDb( fr, kFrameSamples ) ); if( e ) e->PushCaptured( fr ); off += kFrameSamples; }
	if( off ) acc_.erase( acc_.begin(), acc_.begin() + off );
}
void AudioWorker::closeSpeaker() { pumpT_->stop(); if( sink_ ) { sink_->stop(); delete sink_; sink_ = nullptr; out_ = nullptr; } pend_.clear(); fromVoice_.Reset(); }
void AudioWorker::openSpeaker() {
	closeSpeaker(); enh_.Reset(); if( !spkWanted_ ) return; bool fb = false; QAudioDevice d = Pick( QMediaDevices::audioOutputs(), QMediaDevices::defaultAudioOutput(), wantedSpk_, fb );
	if( d.isNull() ) { activeSpk_.clear(); emit speakerStatus( QString(), "No speaker or headphones found." ); return; }
	QAudioFormat f; f.setSampleRate( 48000 ); f.setChannelCount( 1 ); f.setSampleFormat( QAudioFormat::Int16 ); if( !d.isFormatSupported( f ) ) f = d.preferredFormat();
	media::PcmFormat pf = ToPcm( f ); if( !KnownFmt( f ) || !fromVoice_.Init( pf ) ) { activeSpk_.clear(); emit speakerStatus( d.description(), "This output device's audio format is not supported." ); return; }
	sink_ = new QAudioSink( d, f, this ); out_ = sink_->start(); if( !out_ ) { closeSpeaker(); activeSpk_.clear(); emit speakerStatus( d.description(), "The speaker could not be opened." ); return; }
	bytesPerMs_ = qMax( 1, pf.rate * pf.bytesPerFrame() / 1000 );
	connect( sink_, &QAudioSink::stateChanged, this, [this, name = d.description()]( QAudio::State s ) { if( s == QAudio::StoppedState && sink_ && sink_->error() != QAudio::NoError ) { emit speakerStatus( name, "The speaker stopped working." ); if( spkRetries_++ < 3 ) QTimer::singleShot( 1000, this, [this] { openSpeaker(); } ); } } );
	spkFallback_ = fb; activeSpk_ = d.description(); pumpT_->start(); emit speakerStatus( activeSpk_, fb ? "The selected speaker is not available; using " + activeSpk_ + "." : QString() );
}
void AudioWorker::pump() {   // keep ~60 ms queued in the device; the device clock paces how often the engine is asked for a frame
	if( !sink_ || !out_ ) return; auto e = engine(); const int target = bytesPerMs_ * 60; int queued = sink_->bufferSize() - sink_->bytesFree(); int guard = 0; int16_t fr[kFrameSamples];
	while( queued < target && guard++ < 8 ) { if( e ) e->PullPlayback( fr ); else std::fill( fr, fr + kFrameSamples, int16_t( 0 ) ); enh_.FeedReference( fr ); dumpFrame( 1, fr ); std::vector<uint8_t> bytes; fromVoice_.Feed( fr, kFrameSamples, bytes ); if( bytes.empty() ) break;
		if( bytes.size() > (size_t)sink_->bytesFree() ) break; out_->write( (const char *)bytes.data(), (qint64)bytes.size() ); queued += (int)bytes.size(); }
}
void AudioWorker::onInputsChanged() {
	emit devicesChanged(); if( !micWanted_ ) return; bool fb = false; QAudioDevice want = Pick( QMediaDevices::audioInputs(), QMediaDevices::defaultAudioInput(), wantedMic_, fb );
	bool stillThere = false; for( auto &d : QMediaDevices::audioInputs() ) if( d.description() == activeMic_ ) stillThere = true;
	if( !src_ || !stillThere || ( micFallback_ && !fb ) ) { micRetries_ = 0; openMic(); }   // the active device vanished, or the saved one came back
}
void AudioWorker::onOutputsChanged() {
	emit devicesChanged(); if( !spkWanted_ ) return; bool fb = false; Pick( QMediaDevices::audioOutputs(), QMediaDevices::defaultAudioOutput(), wantedSpk_, fb ); bool stillThere = false; for( auto &d : QMediaDevices::audioOutputs() ) if( d.description() == activeSpk_ ) stillThere = true;
	if( !sink_ || !stillThere || ( spkFallback_ && !fb ) ) { spkRetries_ = 0; openSpeaker(); }
}
}
