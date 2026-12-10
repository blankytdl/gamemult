// The Syncplay wire protocol: one JSON object per line over TCP, e.g. {"Hello":{...}} / {"State":{...}}. This file only builds and parses
// lines; who sends what, and when, is in watch_client.cpp and watch_server.cpp. Compatible with Syncplay 1.7.x clients and servers.
#pragma once
#include "watch_util.h"
#include <gl/json.h>
#include <string>
#include <vector>
namespace gl::social::core::watch {
struct Parsed { std::string cmd; Json body; };            // a line may carry several commands: {"Set":{..},"State":{..}}
bool ParseLine( const std::string &line, std::vector<Parsed> &out, std::string &err );   // false: not a JSON object (the other side is dropped)
std::string FileJson( const FileInfo &f ); bool FileFromJson( const Json &j, FileInfo &f );
// ----- client -> server
struct HelloOut { std::string username, passwordMd5, room, featuresJson = "{}"; };
std::string MsgHello( const HelloOut &h );
std::string MsgSetRoom( const std::string &room ); std::string MsgSetFile( const FileInfo &f );
std::string MsgSetReady( bool ready, bool manuallyInitiated, const std::string &forUser = "" );
std::string MsgSetPlaylist( const std::vector<std::string> &files ); std::string MsgSetPlaylistIndex( int index ); std::string MsgSetFeatures( const std::string &featuresJson );
std::string MsgChat( const std::string &text ); std::string MsgList(); std::string MsgError( const std::string &message );
std::string MsgTlsStartRequest();                         // what real clients send first: {"TLS":{"startTLS":"send"}}
std::string MsgTlsAnswer( bool tls );                     // the server's answer: we never do TLS (the virtual LAN is already authenticated), so "false"
struct StateOut {                                         // a State message from either side
	bool hasPlay = false; double position = 0; bool paused = false; bool doSeek = false, hasDoSeek = false; std::string setBy; bool hasSetBy = false;
	double latencyCalc = 0, clientLatencyCalc = 0, clientRtt = 0, serverRtt = 0; bool hasClientPing = false, hasServerPing = false;   // client: latencyCalc echoes the server's stamp, clientLatencyCalc is our own
	int ignoreServer = 0, ignoreClient = 0;
};
std::string MsgStateClient( const StateOut &s ); std::string MsgStateServer( const StateOut &s );
// ----- server -> client
struct HelloIn { std::string username, room, version, motd; Json features; };
bool HelloFromJson( const Json &j, HelloIn &h );
std::string MsgHelloServer( const std::string &username, const std::string &room, const std::string &clientVersion, const std::string &featuresJson, const std::string &motd );
std::string MsgSetUser( const std::string &user, const std::string &room, const FileInfo *file, const char *event /* "joined" | "left" | null */, const std::string &extraEventJson = "" );
std::string MsgSetReadyServer( const std::string &user, int ready /* -1 = unknown */, bool manual, const std::string &setBy );
std::string MsgSetPlaylistServer( const std::string &user, const std::vector<std::string> &files ); std::string MsgSetPlaylistIndexServer( const std::string &user, int index /* -1 = none */ );
std::string MsgChatServer( const std::string &user, const std::string &text );
struct ListEntry { std::string name, room; bool hasFile = false; FileInfo file; int ready = -1; bool controller = false; std::string featuresJson = "{}"; };
std::string MsgListServer( const std::vector<ListEntry> &entries );
}
