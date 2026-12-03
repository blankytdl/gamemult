// Test helper: one GameNetworkingSockets P2P peer (ICE) authenticated with a
// GameLink CA certificate, signaling through the parent process.
//   gl_auth_helper server|client <peer_gen_hex|-> <root_certs_b64_comma_list|->
// stdout: REQ <b64> | IDENT <identity> | READY | SIG <peerIdentity> <hex> | PEER <identity> | OK | FAIL <why>
// stdin : CERT <b64> | NONE | PEERID <identity> | SIGIN <fromIdentity> <hex>
#include <steam/steamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingcustomsignaling.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <iostream>
#include <thread>
#include <mutex>
#include <deque>
#include <chrono>

namespace SteamNetworkingSocketsLib { bool CertStore_AddCertFromBase64( const char *pszBase64, SteamNetworkingErrMsg &errMsg ); }

static const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static std::string b64enc( const unsigned char *d, int n ) {
	std::string o; for ( int i = 0; i < n; i += 3 ) {
		unsigned v = d[i] << 16 | ( i + 1 < n ? d[i+1] << 8 : 0 ) | ( i + 2 < n ? d[i+2] : 0 );
		o += B64[v >> 18 & 63]; o += B64[v >> 12 & 63];
		o += i + 1 < n ? B64[v >> 6 & 63] : '='; o += i + 2 < n ? B64[v & 63] : '=';
	} return o;
}
static std::string b64dec( const std::string &in ) {
	std::string out; int val = 0, bits = -8;
	for ( unsigned char c : in ) { const char *p = strchr( B64, c ); if ( c == '=' || !p ) continue; val = ( val << 6 ) + int( p - B64 ); bits += 6; if ( bits >= 0 ) { out += char( ( val >> bits ) & 255 ); bits -= 8; } }
	return out;
}
static std::string hex( const void *d, int n ) { static const char *h = "0123456789abcdef"; std::string o; for ( int i = 0; i < n; i++ ) { o += h[((unsigned char*)d)[i] >> 4]; o += h[((unsigned char*)d)[i] & 15]; } return o; }
static std::string unhex( const std::string &s ) { std::string o; for ( size_t i = 0; i + 1 < s.size(); i += 2 ) o += (char)strtol( s.substr( i, 2 ).c_str(), nullptr, 16 ); return o; }

static std::mutex g_outMu;
static void out( const std::string &l ) { std::lock_guard<std::mutex> g( g_outMu ); printf( "%s\n", l.c_str() ); fflush( stdout ); }
static std::string idStr( const SteamNetworkingIdentity &i ) { char b[SteamNetworkingIdentity::k_cchMaxString]; i.ToString( b, sizeof(b) ); return b; }

struct Signaling : ISteamNetworkingConnectionSignaling {
	std::string peer;
	bool SendSignal( HSteamNetConnection, const SteamNetConnectionInfo_t &, const void *m, int cb ) override { out( "SIG " + peer + " " + hex( m, cb ) ); return true; }
	void Release() override { delete this; }
};
struct RecvCtx : ISteamNetworkingSignalingRecvContext {
	ISteamNetworkingConnectionSignaling *OnConnectRequest( HSteamNetConnection, const SteamNetworkingIdentity &remote, int ) override { auto *s = new Signaling; s->peer = idStr( remote ); return s; }
	void SendRejectionSignal( const SteamNetworkingIdentity &remote, const void *m, int cb ) override { out( "SIG " + idStr( remote ) + " " + hex( m, cb ) ); }
};

static HSteamNetConnection g_conn = k_HSteamNetConnection_Invalid;
static int g_state = 0; static std::string g_peer, g_endReason; static bool g_server; static int g_flags = 0;
static void OnStatus( SteamNetConnectionStatusChangedCallback_t *p ) {
	auto *s = SteamNetworkingSockets();
	switch ( p->m_info.m_eState ) {
	case k_ESteamNetworkingConnectionState_Connecting:
		if ( g_server && p->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid ) {
			if ( s->AcceptConnection( p->m_hConn ) == k_EResultOK ) g_conn = p->m_hConn; else s->CloseConnection( p->m_hConn, 0, nullptr, false );
		} break;
	case k_ESteamNetworkingConnectionState_Connected:
		g_peer = idStr( p->m_info.m_identityRemote ); g_flags = p->m_info.m_nFlags; g_state = 1; g_conn = p->m_hConn; break;
	case k_ESteamNetworkingConnectionState_ClosedByPeer:
	case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
		g_endReason = p->m_info.m_szEndDebug; g_state = 2; s->CloseConnection( p->m_hConn, 0, nullptr, false ); break;
	default: break;
	}
}

int main( int argc, char **argv ) {
	if ( argc < 4 ) return 2;
	g_server = !strcmp( argv[1], "server" );
	SteamDatagramErrMsg err;
	if ( !GameNetworkingSockets_Init( nullptr, err ) ) { out( std::string( "FAIL init " ) + err ); return 1; }
	auto *u = SteamNetworkingUtils(); auto *s = SteamNetworkingSockets();
	u->SetGlobalCallback_SteamNetConnectionStatusChanged( OnStatus );
	if ( getenv( "GL_GNS_DEBUG" ) ) u->SetDebugOutputFunction( k_ESteamNetworkingSocketsDebugOutputType_Msg, []( ESteamNetworkingSocketsDebugOutputType, const char *m ) { fprintf( stderr, "[gns] %s\n", m ); } );
	SteamNetworkingErrMsg e2;
	// Never allow unauthenticated peers.
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 0 );
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_IPLocalHost_AllowWithoutAuth, 0 );
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable, k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_All );
	{ std::string roots = argv[3]; size_t pos = 0;
	  while ( roots != "-" && pos < roots.size() ) {
		size_t c = roots.find( ',', pos ); std::string one = roots.substr( pos, c == std::string::npos ? c : c - pos );
		if ( !SteamNetworkingSocketsLib::CertStore_AddCertFromBase64( one.c_str(), e2 ) ) { out( std::string( "FAIL root " ) + e2 ); return 1; }
		if ( c == std::string::npos ) break; pos = c + 1; } }
	// Optional TURN relay: GL_TURN="host:port|username|password"; GL_ICE_RELAY_ONLY=1 forces relayed candidates only.
	if ( const char *tn = getenv( "GL_TURN" ) ) {
		std::string v = tn; size_t a = v.find( '|' ), b = v.find( '|', a + 1 );
		std::string srv = "turn:" + v.substr( 0, a ), us = v.substr( a + 1, b - a - 1 ), pw = v.substr( b + 1 );
		u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_ServerList, srv.c_str() );
		u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_UserList, us.c_str() );
		u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_PassList, pw.c_str() );
	}
	if ( getenv( "GL_ICE_RELAY_ONLY" ) ) u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable, k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_Relay );
	unsigned char req[1024]; int cb = sizeof(req);
	if ( !s->GetCertificateRequest( &cb, req, e2 ) ) { out( std::string( "FAIL req " ) + e2 ); return 1; }
	out( "REQ " + b64enc( req, cb ) );
	std::string line; std::getline( std::cin, line );
	if ( line.rfind( "CERT ", 0 ) == 0 ) {
		std::string der = b64dec( line.substr( 5 ) );
		if ( !s->SetCertificate( der.data(), (int)der.size(), e2 ) ) { out( std::string( "FAIL setcert " ) + e2 ); return 1; }
	}
	for ( int i = 0; i < 300; i++ ) { SteamNetAuthenticationStatus_t st; if ( s->GetAuthenticationStatus( &st ) == k_ESteamNetworkingAvailability_Current ) break; s->RunCallbacks(); std::this_thread::sleep_for( std::chrono::milliseconds(10) ); }
	SteamNetworkingIdentity me; { SteamNetworkingIdentity t; t.Clear(); s->GetIdentity( &t ); me = t; } out( "IDENT " + idStr( me ) );

	std::mutex mu; std::deque<std::pair<std::string,std::string>> inbox;
	std::thread reader( [&] { std::string l; while ( std::getline( std::cin, l ) ) { if ( l.rfind( "SIGIN ", 0 ) == 0 ) { size_t sp = l.find( ' ', 6 ); std::lock_guard<std::mutex> g( mu ); inbox.push_back( { l.substr( 6, sp - 6 ), l.substr( sp + 1 ) } ); } } } );
	reader.detach();
	if ( g_server ) { s->CreateListenSocketP2P( 0, 0, nullptr ); out( "READY" ); }
	else {
		SteamNetworkingIdentity peer; peer.Clear();
		if ( !peer.ParseString( argv[2] ) ) { out( "FAIL bad peer identity" ); return 1; }
		auto *sg = new Signaling; sg->peer = argv[2];
		g_conn = s->ConnectP2PCustomSignaling( sg, &peer, 0, 0, nullptr );
	}
	RecvCtx ctx; auto t0 = std::chrono::steady_clock::now(); bool sent = false;
	while ( std::chrono::steady_clock::now() - t0 < std::chrono::seconds(12) ) {
		for ( ;; ) { std::pair<std::string,std::string> m; { std::lock_guard<std::mutex> g( mu ); if ( inbox.empty() ) break; m = inbox.front(); inbox.pop_front(); }
			std::string raw = unhex( m.second ); s->ReceivedP2PCustomSignal( raw.data(), (int)raw.size(), &ctx ); }
		s->RunCallbacks();
		if ( g_state == 1 ) {
			if ( !sent ) { out( "PEER " + g_peer ); out( std::string( "RELAYED " ) + ( ( g_flags & k_nSteamNetworkConnectionInfoFlags_Relayed ) ? "yes" : "no" ) ); if ( !g_server ) s->SendMessageToConnection( g_conn, "hello", 5, k_nSteamNetworkingSend_Reliable, nullptr ); sent = true; }
			SteamNetworkingMessage_t *m = nullptr;
			if ( s->ReceiveMessagesOnConnection( g_conn, &m, 1 ) > 0 ) {
				bool ok = m->m_cbSize == 5 && !memcmp( m->m_pData, "hello", 5 );
				if ( g_server ) { s->SendMessageToConnection( g_conn, m->m_pData, m->m_cbSize, k_nSteamNetworkingSend_Reliable, nullptr ); m->Release(); for ( int i = 0; i < 50; i++ ) { s->RunCallbacks(); std::this_thread::sleep_for( std::chrono::milliseconds(10) ); } out( "OK" ); return 0; }
				m->Release(); if ( ok ) { out( "OK" ); return 0; }
			}
		}
		if ( g_state == 2 ) { out( "FAIL closed: " + g_endReason ); return 3; }
		std::this_thread::sleep_for( std::chrono::milliseconds(2) );
	}
	out( "FAIL timeout" ); return 4;
}
