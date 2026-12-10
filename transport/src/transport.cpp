#include <gl/transport.h>
#include <gl/http.h>
#include <gl/json.h>
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingcustomsignaling.h>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace SteamNetworkingSocketsLib { bool CertStore_AddCertFromBase64( const char *pszBase64, SteamNetworkingErrMsg &errMsg ); }

namespace gl {
static bool SplitHP( const std::string &s, std::string &host, int &port ) {   // "host:port" (host without brackets)
	size_t c = s.rfind( ':' ); if ( c == std::string::npos || c == 0 || c + 1 >= s.size() ) return false; int p = atoi( s.c_str() + c + 1 ); if ( p <= 0 || p > 65535 ) return false; host = s.substr( 0, c ); port = p; return true;
}
namespace {
const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string B64Enc( const unsigned char *d, int n ) { std::string o; for ( int i = 0; i < n; i += 3 ) { unsigned v = d[i] << 16 | ( i + 1 < n ? d[i + 1] << 8 : 0 ) | ( i + 2 < n ? d[i + 2] : 0 ); o += B64[v >> 18 & 63]; o += B64[v >> 12 & 63]; o += i + 1 < n ? B64[v >> 6 & 63] : '='; o += i + 2 < n ? B64[v & 63] : '='; } return o; }
std::string B64Dec( const std::string &in ) { std::string out; int val = 0, bits = -8; for ( unsigned char c : in ) { const char *p = c ? strchr( B64, c ) : nullptr; if ( c == '=' || !p ) continue; val = ( val << 6 ) + int( p - B64 ); bits += 6; if ( bits >= 0 ) { out += char( ( val >> bits ) & 255 ); bits -= 8; } } return out; }
std::string HexOf( const void *d, int n ) { return ToHex( (const unsigned char *)d, n ); }
std::string UnHex( const std::string &s ) { std::string o; for ( size_t i = 0; i + 1 < s.size(); i += 2 ) o += (char)strtol( s.substr( i, 2 ).c_str(), nullptr, 16 ); return o; }
long long NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count(); }
std::string PeerHexFromIdentity( const SteamNetworkingIdentity &i ) { int n = 0; const uint8_t *b = i.GetGenericBytes( n ); return ( b && n == 32 ) ? HexOf( b, n ) : ""; }
Transport *g_self = nullptr;
}

struct Transport::Sig final : ISteamNetworkingConnectionSignaling {
	Transport *t; std::string peer;
	bool SendSignal( HSteamNetConnection, const SteamNetConnectionInfo_t &, const void *m, int cb ) override { t->EnqueueSignal( peer, HexOf( m, cb ) ); return true; }   // never blocks GNS
	void Release() override { delete this; }
};
struct Transport::Ctx final : ISteamNetworkingSignalingRecvContext {
	Transport *t;
	ISteamNetworkingConnectionSignaling *OnConnectRequest( HSteamNetConnection, const SteamNetworkingIdentity &remote, int ) override { auto *s = new Sig; s->t = t; s->peer = PeerHexFromIdentity( remote ); return s; }
	void SendRejectionSignal( const SteamNetworkingIdentity &remote, const void *m, int cb ) override { t->EnqueueSignal( PeerHexFromIdentity( remote ), HexOf( m, cb ) ); }
};

Transport::Transport() {}
Transport::~Transport() { Stop(); }
void Transport::SetCallbacks( ConnectedFn c, MessageFn m, ClosedFn x ) { onConn_ = c; onMsg_ = m; onClosed_ = x; }

bool Transport::Http( const char *method, const std::string &path, const std::string &body, int &status, std::string &out, bool signedReq ) {
	HttpResponse r = signedReq ? SignedRequest( id_, method, o_.host, o_.port, path, body, o_.httpTimeoutMs ) : HttpRequest( method, o_.host, o_.port, path, body, {}, o_.httpTimeoutMs );
	status = r.status; out = r.body; return r.error.empty();
}

bool Transport::Provision( std::string &err ) {
	auto *s = SteamNetworkingSockets(); SteamNetworkingErrMsg e2; unsigned char req[1024]; int cb = sizeof( req );
	if ( !s->GetCertificateRequest( &cb, req, e2 ) ) { err = std::string( "certificate request: " ) + e2; return false; }
	int st; std::string out;
	if ( !Http( "POST", "/v1/cert/issue", "{\"request\":\"" + B64Enc( req, cb ) + "\"}", st, out, true ) ) { err = "cannot reach the GameLink server"; return false; }
	Json j; if ( st == 403 ) { err = "this player key has been revoked by the server"; return false; }
	if ( st != 200 || !ParseJson( out, j ) ) { err = "certificate refused by server (HTTP " + std::to_string( st ) + ")"; return false; }
	std::string der = B64Dec( j.str( "cert" ) ); long long exp = (long long)j.num( "expires" );
	if ( !s->SetCertificate( der.data(), (int)der.size(), e2 ) ) { err = std::string( "certificate rejected locally: " ) + e2; return false; }
	long long life = exp * 1000 - NowMs(); if ( life < 2000 ) life = 2000;
	{ std::lock_guard<std::mutex> g( mu_ ); refreshAtMs_ = NowMs() + life * o_.refreshPercent / 100; }
	if ( o_.useTurn ) {   // relay credentials are optional: servers without TURN answer 503
		if ( Http( "POST", "/v1/turn/creds", "", st, out, true ) && st == 200 && ParseJson( out, j ) && !j.str( "server" ).empty() ) {
			auto *u = SteamNetworkingUtils(); std::string srv = "turn:" + j.str( "server" );
			// Networks that block UDP: carry the relay leg over the TLS tunnel (a local UDP port stands in for the TURN server).
			std::string tlsAddr = j.str( "server_tls" ), tlsHost; int tlsPort = 0; bool haveTls = !tlsAddr.empty() && SplitHP( tlsAddr, tlsHost, tlsPort );
			if ( !tunnel_ && o_.tcpRelay == "always" && !haveTls ) { err = "TCP relay requested, but this server does not offer one"; return false; }
			if ( !tunnel_ && o_.tcpRelay != "never" && haveTls ) {
				bool want = o_.tcpRelay == "always";
				if ( !want && !udpChecked_ ) { std::string h; int pt; udpOk_ = !SplitHP( j.str( "server" ), h, pt ) || UdpReachable( h, pt, 3600 ); udpChecked_ = true; }
				want = want || !udpOk_;
				if ( want ) { auto tn = std::make_unique<UdpTlsTunnel>(); std::string terr; if ( tn->Start( tlsHost, tlsPort, caPubHex_, terr ) ) tunnel_ = std::move( tn ); else { lastTunnelError_ = terr; if ( o_.tcpRelay == "always" ) { err = "TCP relay unavailable: " + terr; return false; } } }
			}
			if ( tunnel_ ) { srv = "turn:" + tunnel_->LocalAddress() + ":" + std::to_string( tunnel_->LocalPort() ); relayForced_ = true; }
			const bool turnServerSet = u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_ServerList, srv.c_str() );
			const bool turnUserSet = u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_UserList, j.str( "username" ).c_str() );
			const bool turnPassSet = u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_TURN_PassList, j.str( "password" ).c_str() );
			char configuredTurn[512] = {};
			size_t configuredTurnBytes = sizeof( configuredTurn );
			ESteamNetworkingConfigDataType configuredTurnType = k_ESteamNetworkingConfig_String;
			const auto turnRead = u->GetConfigValue( k_ESteamNetworkingConfig_P2P_TURN_ServerList, k_ESteamNetworkingConfig_Global, 0, &configuredTurnType, configuredTurn, &configuredTurnBytes );
			if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] TURN config server=%s set(server/user/pass)=%d/%d/%d read=%d value=%s tunnel=%d\\n", srv.c_str(), turnServerSet, turnUserSet, turnPassSet, (int)turnRead, configuredTurn, tunnel_ != nullptr );
			if ( !turnServerSet || !turnUserSet || !turnPassSet || turnRead < 0 || srv != configuredTurn ) {
				err = "GameNetworkingSockets rejected the TURN relay configuration";
				return false;
			}
		}
	}
	return true;
}

bool Transport::IsRevoked( const std::string &peerHex ) const { std::lock_guard<std::mutex> g( const_cast<std::mutex &>( mu_ ) ); return revoked_.count( peerHex ) > 0; }
bool Transport::FetchRevocations() {
	int st; std::string out; Json j;
	if ( !Http( "GET", "/v1/revoked", "", st, out, false ) || st != 200 || !ParseJson( out, j ) || j.type != Json::Obj ) return false;
	auto *ks = j.get( "keys" ); if ( !ks || ks->type != Json::Arr ) return false;
	std::vector<std::string> keys; for ( auto &k : ks->a ) if ( k.type == Json::Str && k.s.size() == 64 ) keys.push_back( k.s ); else return false;
	long long updated = (long long)j.num( "updated" ); std::string payload = "GLREV1\n" + std::to_string( updated ) + "\n";   // must equal server RevocationPayload (sorted keys, "\n"-joined)
	for ( size_t i = 0; i < keys.size(); i++ ) payload += ( i ? "\n" : "" ) + keys[i];
	if ( !VerifyEd25519( caPubHex_, payload, j.str( "sig" ) ) ) return false;   // only the CA we pinned can revoke
	std::lock_guard<std::mutex> g( mu_ ); if ( updated < revUpdated_ ) return false;   // never roll back to an older list
	revUpdated_ = updated; revoked_ = std::set<std::string>( keys.begin(), keys.end() ); return true;
}

// Field diagnostics: GL_GNS_DEBUG=msg|verbose prints GameNetworkingSockets' own log to stderr (never enabled by default).
static void GnsDebugOut( ESteamNetworkingSocketsDebugOutputType, const char *msg ) { fprintf( stderr, "[gns] %s\n", msg ); fflush( stderr ); }
bool Transport::Start( const TransportOptions &o, std::string &err ) {
	if ( running_ ) { err = "already started"; return false; }
	o_ = o; g_self = this;
	if ( o.identityPath.empty() ) { if ( !id_.CreateEphemeral() ) { err = "cannot create identity"; return false; } }
	else if ( !id_.LoadOrCreate( o.identityPath, err ) ) return false;
	int st; std::string out; Json j;
	if ( !Http( "GET", "/v1/info", "", st, out, false ) || st != 200 || !ParseJson( out, j ) ) { err = "cannot reach the GameLink server at " + o.host + ":" + std::to_string( o.port ); return false; }
	std::string caPub = j.str( "ca_pub" ); caPubHex_ = caPub;
	if ( !o.pinnedCaPubHex.empty() && caPub != o.pinnedCaPubHex ) { err = "server CA does not match the invite (possible impostor server); refusing to connect"; return false; }
	std::string stun = j.str( "stun" );
	if ( !Http( "GET", "/v1/cert/ca", "", st, out, false ) || st != 200 || !ParseJson( out, j ) ) { err = "cannot fetch the server CA"; return false; }
	std::string root = j.str( "root" ), rootRaw = B64Dec( root ), pubRaw = UnHex( caPub );
	if ( pubRaw.size() != 32 || rootRaw.find( pubRaw ) == std::string::npos ) { err = "server CA certificate does not match its advertised key"; return false; }
	SteamDatagramErrMsg gerr;
	if ( !GameNetworkingSockets_Init( nullptr, gerr ) ) { err = std::string( "GameNetworkingSockets init: " ) + gerr; return false; }
	auto *u = SteamNetworkingUtils(); auto *s = SteamNetworkingSockets(); SteamNetworkingErrMsg e2;
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 0 );
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_IPLocalHost_AllowWithoutAuth, 0 );
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable, ( o.relayOnly || relayForced_ ) ? k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_Relay : k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_All );
	if ( !stun.empty() ) u->SetGlobalConfigValueString( k_ESteamNetworkingConfig_P2P_STUN_ServerList, stun.c_str() );   // only the invite's own server, never a third party
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_TimeoutConnected, o.peerTimeoutMs );
	u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_TimeoutInitial, 10000 );
	u->SetGlobalCallback_SteamNetConnectionStatusChanged( StatusThunk );
	if ( !SteamNetworkingSocketsLib::CertStore_AddCertFromBase64( root.c_str(), e2 ) ) { err = std::string( "cannot trust server CA: " ) + e2; GameNetworkingSockets_Kill(); return false; }
	if ( !Provision( err ) ) { tunnel_.reset(); GameNetworkingSockets_Kill(); return false; }
	if ( relayForced_ ) u->SetGlobalConfigValueInt32( k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable, k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_Relay );   // UDP is blocked (or tunnel forced): direct candidates cannot work, do not wait for them to fail
	for ( int i = 0; i < 300; i++ ) { SteamNetAuthenticationStatus_t as; if ( s->GetAuthenticationStatus( &as ) == k_ESteamNetworkingAvailability_Current ) break; s->RunCallbacks(); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
	if ( const char *dbg = getenv( "GL_GNS_DEBUG" ) ) u->SetDebugOutputFunction( std::string( dbg ) == "verbose" ? k_ESteamNetworkingSocketsDebugOutputType_Verbose : k_ESteamNetworkingSocketsDebugOutputType_Msg, GnsDebugOut );
	FetchRevocations();   // best effort: a revoked peer must not get in during the first poll interval
	nextRevMs_ = NowMs() + o.revocationPollMs;
	group_ = s->CreatePollGroup(); running_ = true;
	pump_ = std::thread( &Transport::PumpLoop, this ); poll_ = std::thread( &Transport::PollLoop, this ); send_ = std::thread( &Transport::SendLoop, this ); refresh_ = std::thread( &Transport::RefreshLoop, this );
	return true;
}

void Transport::Stop() {
	if ( !running_ ) return;
	auto *s = SteamNetworkingSockets();
	// 1) Say goodbye while the signaling sender and pump are still running: for P2P connections the close notice
	//    travels through signaling, so it must be flushed before those threads stop.
	{ std::lock_guard<std::mutex> g( mu_ ); for ( auto &kv : peers_ ) s->CloseConnection( kv.first, 0, "shutdown", true ); peers_.clear(); }
	for ( int i = 0; i < 60; i++ ) { { std::lock_guard<std::mutex> g( mu_ ); if ( outbox_.empty() && i >= 5 ) break; } std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
	std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) );   // let the last POST complete
	// 2) now stop everything
	running_ = false; cv_.notify_all();
	for ( auto *t : { &pump_, &poll_, &send_, &refresh_ } ) if ( t->joinable() ) t->join();
	if ( listen_ != k_HSteamListenSocket_Invalid ) s->CloseListenSocket( listen_ ); listen_ = k_HSteamListenSocket_Invalid;
	if ( group_ != k_HSteamNetPollGroup_Invalid ) s->DestroyPollGroup( group_ ); group_ = k_HSteamNetPollGroup_Invalid;
	GameNetworkingSockets_Kill(); g_self = nullptr;
}

bool Transport::Listen() { listen_ = SteamNetworkingSockets()->CreateListenSocketP2P( 0, 0, nullptr ); return listen_ != k_HSteamListenSocket_Invalid; }
HSteamNetConnection Transport::Connect( const std::string &peerHex ) {
	std::string raw = UnHex( peerHex ); if ( raw.size() != 32 ) return k_HSteamNetConnection_Invalid;
	SteamNetworkingIdentity id; id.Clear(); id.SetGenericBytes( raw.data(), 32 );
	auto *sg = new Sig; sg->t = this; sg->peer = peerHex;
	HSteamNetConnection c = SteamNetworkingSockets()->ConnectP2PCustomSignaling( sg, &id, 0, 0, nullptr );
	if ( c != k_HSteamNetConnection_Invalid ) { SteamNetworkingSockets()->SetConnectionPollGroup( c, group_ ); std::lock_guard<std::mutex> g( mu_ ); peers_[c] = ""; }   // identity filled in once authenticated
	return c;
}
bool Transport::Send( HSteamNetConnection c, const void *d, size_t n, bool reliable ) {
	int flags = ( reliable ? k_nSteamNetworkingSend_Reliable : k_nSteamNetworkingSend_Unreliable ) | k_nSteamNetworkingSend_NoNagle;   // NoNagle: lowest latency
	return SteamNetworkingSockets()->SendMessageToConnection( c, d, (uint32)n, flags, nullptr ) == k_EResultOK;
}
void Transport::Close( HSteamNetConnection c ) { SteamNetworkingSockets()->CloseConnection( c, 0, "closed", false ); std::lock_guard<std::mutex> g( mu_ ); peers_.erase( c ); }
bool Transport::GetStats( HSteamNetConnection c, PeerStats &o ) {
	SteamNetConnectionRealTimeStatus_t st; SteamNetConnectionInfo_t info; auto *s = SteamNetworkingSockets();
	if ( s->GetConnectionRealTimeStatus( c, &st, 0, nullptr ) != k_EResultOK || !s->GetConnectionInfo( c, &info ) ) return false;
	o.pingMs = st.m_nPing; o.quality = st.m_flConnectionQualityLocal; o.outPacketsPerSec = st.m_flOutPacketsPerSec; o.pendingBytes = st.m_cbPendingUnreliable + st.m_cbPendingReliable;
	o.relayed = ( info.m_nFlags & k_nSteamNetworkConnectionInfoFlags_Relayed ) != 0; return true;
}

void Transport::StatusThunk( SteamNetConnectionStatusChangedCallback_t *p ) { if ( g_self ) g_self->OnStatus( p ); }
void Transport::OnStatus( SteamNetConnectionStatusChangedCallback_t *p ) {
	auto *s = SteamNetworkingSockets();
	if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] conn=%u %d -> %d (%s)\n", p->m_hConn, (int)p->m_eOldState, (int)p->m_info.m_eState, p->m_info.m_szEndDebug );
	switch ( p->m_info.m_eState ) {
	case k_ESteamNetworkingConnectionState_Connecting:
		if ( p->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid ) {   // incoming
			if ( s->AcceptConnection( p->m_hConn ) == k_EResultOK ) { bool pg = s->SetConnectionPollGroup( p->m_hConn, group_ ); if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] accept conn=%u pollgroup ok=%d group=%u\n", p->m_hConn, pg ? 1 : 0, (unsigned)group_ ); std::lock_guard<std::mutex> g( mu_ ); peers_[p->m_hConn] = ""; }
			else s->CloseConnection( p->m_hConn, 0, nullptr, false );
		}
		break;
	case k_ESteamNetworkingConnectionState_Connected: {
		std::string peer = PeerHexFromIdentity( p->m_info.m_identityRemote );   // from the CA-signed certificate, i.e. authenticated
		if ( peer.empty() ) { s->CloseConnection( p->m_hConn, 0, "unexpected identity type", false ); break; }
		{ std::lock_guard<std::mutex> g( mu_ ); peers_[p->m_hConn] = peer; }
		if ( onConn_ ) onConn_( p->m_hConn, peer, ( p->m_info.m_nFlags & k_nSteamNetworkConnectionInfoFlags_Relayed ) != 0 ); break; }
	case k_ESteamNetworkingConnectionState_ClosedByPeer:
	case k_ESteamNetworkingConnectionState_ProblemDetectedLocally: {
		std::string peer; { std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( p->m_hConn ); if ( it != peers_.end() ) { peer = it->second; peers_.erase( it ); } }
		std::string why = p->m_info.m_szEndDebug; s->CloseConnection( p->m_hConn, 0, nullptr, false ); if ( onClosed_ ) onClosed_( p->m_hConn, peer, why ); break; }
	default: break;
	}
}

void Transport::EnqueueSignal( const std::string &peerHex, const std::string &hexPayload ) {
	if ( peerHex.size() != 64 ) { if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] signal dropped: unknown peer id (%zu chars)\n", peerHex.size() ); return; }
	if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] signal out (%zu bytes of hex)\n", hexPayload.size() );
	{ std::lock_guard<std::mutex> g( mu_ ); if ( outbox_.size() < 512 ) outbox_.push_back( { peerHex, hexPayload } ); } cv_.notify_all();
}
void Transport::SendLoop() {
	while ( running_ ) {
		std::pair<std::string, std::string> m;
		{ std::unique_lock<std::mutex> l( mu_ ); cv_.wait_for( l, std::chrono::milliseconds( 200 ), [&] { return !outbox_.empty() || !running_; } ); if ( outbox_.empty() ) continue; m = outbox_.front(); outbox_.pop_front(); }
		int st; std::string out; Http( "POST", "/v1/signal/send", "{\"to\":\"" + m.first + "\",\"type\":\"gns\",\"payload\":{\"hex\":\"" + m.second + "\"}}", st, out, true );   // GNS retries lost signals itself
	}
}
void Transport::PollLoop() {
	while ( running_ ) {
		int st; std::string out; Json j;
		if ( !Http( "GET", "/v1/signal/poll?wait=1", "", st, out, true ) || st != 200 || !ParseJson( out, j ) || j.type != Json::Arr ) { for ( int i = 0; i < 5 && running_; i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); continue; }
		std::lock_guard<std::mutex> g( mu_ );
		for ( auto &m : j.a ) if ( m.str( "type" ) == "gns" ) if ( auto *pl = m.get( "payload" ) ) if ( inbox_.size() < 512 ) inbox_.push_back( { m.str( "from" ), pl->str( "hex" ) } );
	}
}
void Transport::RefreshLoop() {
	while ( running_ ) {
		long long at, rv; { std::unique_lock<std::mutex> l( mu_ ); at = refreshAtMs_; rv = nextRevMs_; long long wait = std::min( at, rv ) - NowMs(); if ( wait > 0 ) { cv_.wait_for( l, std::chrono::milliseconds( std::min<long long>( wait, 500 ) ) ); continue; } }
		if ( NowMs() >= rv ) { FetchRevocations(); std::lock_guard<std::mutex> g( mu_ ); nextRevMs_ = NowMs() + o_.revocationPollMs; }
		if ( NowMs() >= at ) { std::string err; if ( Provision( err ) ) refreshes_++; else { for ( int i = 0; i < 50 && running_; i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) ); } }   // retry in 5 s
	}
}
void Transport::PumpLoop() {
	auto *s = SteamNetworkingSockets(); Ctx ctx; ctx.t = this; SteamNetworkingMessage_t *msgs[32];
	struct Pending { HSteamNetConnection conn; std::string data; long long at; };
	std::deque<Pending> pending;   // messages that arrived before their connection's "connected" callback was processed
	auto peerOf = [&]( HSteamNetConnection c, bool &known ) { std::lock_guard<std::mutex> g( mu_ ); auto it = peers_.find( c ); known = it != peers_.end(); return known ? it->second : std::string(); };
	while ( running_ ) {
		for ( ;; ) { std::pair<std::string, std::string> m; { std::lock_guard<std::mutex> g( mu_ ); if ( inbox_.empty() ) break; m = inbox_.front(); inbox_.pop_front(); } std::string raw = UnHex( m.second ); if ( getenv( "GL_TRANSPORT_DEBUG" ) ) fprintf( stderr, "[transport] signal in (%zu bytes)\n", raw.size() ); s->ReceivedP2PCustomSignal( raw.data(), (int)raw.size(), &ctx ); }
		s->RunCallbacks();
		// 1) retry held messages (their Connected callback has now run), preserving order; drop stale/orphaned ones
		for ( auto it = pending.begin(); it != pending.end(); ) {
			bool known; std::string peer = peerOf( it->conn, known );
			if ( known && !peer.empty() ) { if ( onMsg_ ) onMsg_( it->conn, peer, (const uint8_t *)it->data.data(), it->data.size() ); it = pending.erase( it ); }
			else if ( !known || NowMs() - it->at > 3000 ) it = pending.erase( it );
			else ++it;
		}
		// 2) new messages: deliver, or hold if the peer is not authenticated yet
		int n = s->ReceiveMessagesOnPollGroup( group_, msgs, 32 );
		for ( int i = 0; i < n; i++ ) {
			bool known; std::string peer = peerOf( msgs[i]->m_conn, known ); bool held = false;
			for ( auto &p : pending ) if ( p.conn == msgs[i]->m_conn ) held = true;   // keep per-connection order
			if ( known && !peer.empty() && !held ) { if ( onMsg_ ) onMsg_( msgs[i]->m_conn, peer, (const uint8_t *)msgs[i]->m_pData, (size_t)msgs[i]->m_cbSize ); }
			else if ( known && pending.size() < 256 ) pending.push_back( { msgs[i]->m_conn, std::string( (const char *)msgs[i]->m_pData, (size_t)msgs[i]->m_cbSize ), NowMs() } );
			msgs[i]->Release();
		}
		if ( n == 0 ) std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
	}
}
}
