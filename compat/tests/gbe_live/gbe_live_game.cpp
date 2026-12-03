// Minimal "game": lobby + Steam networking messages + P2P sockets, run as host or client. Exit 0 = every step worked.
#include <steam/steam_api.h>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <thread>
#include <string>
#include <vector>
static double Now() { return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }
static void Pump( double s ) { double e = Now() + s; while ( Now() < e ) { SteamAPI_RunCallbacks(); std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } }
struct Game {
	bool host; CSteamID lobby; bool lobbyReady = false, joined = false, gotList = false; std::vector<CSteamID> found; CSteamID hostId;
	CCallResult<Game, LobbyCreated_t> crCreate; CCallResult<Game, LobbyMatchList_t> crList; CCallResult<Game, LobbyEnter_t> crEnter;
	void OnCreate( LobbyCreated_t *r, bool io ) { if ( !io && r->m_eResult == k_EResultOK ) { lobby = CSteamID( r->m_ulSteamIDLobby ); lobbyReady = true; } }
	void OnList( LobbyMatchList_t *r, bool io ) { gotList = true; if ( !io ) for ( uint32 i = 0; i < r->m_nLobbiesMatching; i++ ) found.push_back( SteamMatchmaking()->GetLobbyByIndex( i ) ); }
	void OnEnter( LobbyEnter_t *r, bool io ) { if ( !io && r->m_EChatRoomEnterResponse == k_EChatRoomEnterResponseSuccess ) { lobby = CSteamID( r->m_ulSteamIDLobby ); joined = true; } }
};
struct Net {   // what a real game registers: accept message sessions, accept / track P2P connections
	HSteamNetConnection pending = k_HSteamNetConnection_Invalid; bool listening = false; int sessReq = 0, connEv = 0;
	STEAM_CALLBACK( Net, OnSess, SteamNetworkingMessagesSessionRequest_t );
	STEAM_CALLBACK( Net, OnConn, SteamNetConnectionStatusChangedCallback_t );
};
void Net::OnSess( SteamNetworkingMessagesSessionRequest_t *p ) { sessReq++; SteamNetworkingMessages()->AcceptSessionWithUser( p->m_identityRemote ); printf( "  (session request accepted)\n" ); fflush( stdout ); }
void Net::OnConn( SteamNetConnectionStatusChangedCallback_t *p ) { connEv++; if ( listening && p->m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting ) { pending = p->m_hConn; SteamNetworkingSockets()->AcceptConnection( p->m_hConn ); printf( "  (p2p connection accepted)\n" ); fflush( stdout ); } }
static int Step( bool ok, const char *what ) { printf( "[%s] %s\n", ok ? "ok" : "FAIL", what ); fflush( stdout ); return ok ? 0 : 1; }
int main( int argc, char **argv ) {
	bool host = argc > 1 && !strcmp( argv[1], "host" ); Game g; g.host = host; int fails = 0;
	if ( !SteamAPI_Init() ) { printf( "[FAIL] SteamAPI_Init\n" ); return 2; }
	printf( "role=%s me=%llu name=%s\n", host ? "host" : "client", (unsigned long long)SteamUser()->GetSteamID().ConvertToUint64(), SteamFriends()->GetPersonaName() ); fflush( stdout );
	auto *msg = SteamNetworkingMessages(); auto *sock = SteamNetworkingSockets(); Net net;
	SteamNetworkingUtils()->InitRelayNetworkAccess();
	if ( host ) {
		g.crCreate.Set( SteamMatchmaking()->CreateLobby( k_ELobbyTypePublic, 4 ), &g, &Game::OnCreate ); for ( int i = 0; i < 100 && !g.lobbyReady; i++ ) Pump( 0.1 );
		fails += Step( g.lobbyReady, "host: lobby created" ); if ( !g.lobbyReady ) return 1;
		SteamMatchmaking()->SetLobbyData( g.lobby, "map", "de_test" ); SteamMatchmaking()->SetLobbyJoinable( g.lobby, true );
		printf( "LOBBY %llu\n", (unsigned long long)g.lobby.ConvertToUint64() ); fflush( stdout );
		HSteamListenSocket ls = sock->CreateListenSocketP2P( 7, 0, nullptr ); net.listening = true; HSteamNetConnection conn = k_HSteamNetConnection_Invalid; bool gotMsg = false, gotSock = false; double end = Now() + 60;
		while ( Now() < end && !( gotMsg && gotSock ) ) {
			Pump( 0.05 ); SteamNetworkingMessage_t *m[4]; int n = msg->ReceiveMessagesOnChannel( 0, m, 4 );
			for ( int i = 0; i < n; i++ ) { std::string st( (const char *)m[i]->m_pData ); if ( st == "ping-msg" ) { gotMsg = true; const char *r = "pong-msg"; msg->SendMessageToUser( m[i]->m_identityPeer, r, strlen( r ) + 1, k_nSteamNetworkingSend_Reliable, 0 ); } m[i]->Release(); }
			if ( net.pending != k_HSteamNetConnection_Invalid ) conn = net.pending;
			if ( conn != k_HSteamNetConnection_Invalid ) { SteamNetworkingMessage_t *sm[4]; int k = sock->ReceiveMessagesOnConnection( conn, sm, 4 ); for ( int i = 0; i < k; i++ ) { std::string st( (const char *)sm[i]->m_pData ); if ( st == "ping-sock" ) { gotSock = true; const char *r = "pong-sock"; sock->SendMessageToConnection( conn, r, strlen( r ) + 1, k_nSteamNetworkingSend_Reliable, nullptr ); } sm[i]->Release(); } }
		}
		fails += Step( gotMsg, "host: received a Steam networking message and replied" ); fails += Step( gotSock, "host: received data over a P2P socket and replied" ); Pump( 2 );
		printf( fails ? "RESULT FAIL\n" : "RESULT PASS\n" ); return fails ? 1 : 0;
	}
	SteamMatchmaking()->AddRequestLobbyListStringFilter( "map", "de_test", k_ELobbyComparisonEqual );
	for ( int attempt = 0; attempt < 40 && g.found.empty(); attempt++ ) { g.gotList = false; g.found.clear(); g.crList.Set( SteamMatchmaking()->RequestLobbyList(), &g, &Game::OnList ); for ( int i = 0; i < 50 && !g.gotList; i++ ) Pump( 0.1 ); if ( g.found.empty() ) Pump( 1 ); }
	fails += Step( !g.found.empty(), "client: found the host's lobby through the lobby list" ); if ( g.found.empty() ) return 1;
	g.crEnter.Set( SteamMatchmaking()->JoinLobby( g.found[0] ), &g, &Game::OnEnter ); for ( int i = 0; i < 100 && !g.joined; i++ ) Pump( 0.1 );
	fails += Step( g.joined, "client: joined the lobby" ); if ( !g.joined ) return 1;
	const char *map = SteamMatchmaking()->GetLobbyData( g.lobby, "map" ); fails += Step( map && !strcmp( map, "de_test" ), "client: lobby data arrived (map=de_test)" );
	CSteamID owner = SteamMatchmaking()->GetLobbyOwner( g.lobby ); fails += Step( owner.IsValid(), "client: knows who the host is" );
	SteamNetworkingIdentity id; id.SetSteamID( owner ); const char *p = "ping-msg"; bool gotPong = false; double end = Now() + 40;
	while ( Now() < end && !gotPong ) { msg->SendMessageToUser( id, p, strlen( p ) + 1, k_nSteamNetworkingSend_Reliable, 0 ); Pump( 1.0 ); SteamNetworkingMessage_t *m[4]; int n = msg->ReceiveMessagesOnChannel( 0, m, 4 ); for ( int i = 0; i < n; i++ ) { if ( !strcmp( (const char *)m[i]->m_pData, "pong-msg" ) ) gotPong = true; m[i]->Release(); } }
	fails += Step( gotPong, "client: sent a Steam networking message and got the reply" );
	HSteamNetConnection c = sock->ConnectP2P( id, 7, 0, nullptr ); bool sockPong = false; end = Now() + 40; bool sent = false;
	while ( Now() < end && !sockPong ) { Pump( 0.2 ); SteamNetConnectionInfo_t info; if ( sock->GetConnectionInfo( c, &info ) && info.m_eState == k_ESteamNetworkingConnectionState_Connected && !sent ) { const char *s = "ping-sock"; sock->SendMessageToConnection( c, s, strlen( s ) + 1, k_nSteamNetworkingSend_Reliable, nullptr ); sent = true; }
		SteamNetworkingMessage_t *m[4]; int n = sock->ReceiveMessagesOnConnection( c, m, 4 ); for ( int i = 0; i < n; i++ ) { if ( !strcmp( (const char *)m[i]->m_pData, "pong-sock" ) ) sockPong = true; m[i]->Release(); } }
	fails += Step( sockPong, "client: P2P socket connected, sent data and got the reply" );
	printf( fails ? "RESULT FAIL\n" : "RESULT PASS\n" ); return fails ? 1 : 0;
}
