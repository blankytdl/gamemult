// Watch together over the chat: the signed "watch" announcement. A member can invite the other members of a room; strangers, non-members, replays,
// stale or malformed announcements are ignored. Reuses the in-memory network and hostile client of call_test.cpp.
#define main call_test_main
#include "call_test.cpp"
#undef main
static std::string OpenBody( int ctr, const std::string &host = "10.77.0.1", int port = 8999 ) { return "{\"op\":\"open\",\"ctr\":" + std::to_string( ctr ) + ",\"host\":\"" + host + "\",\"port\":" + std::to_string( port ) + ",\"pass\":\"abc\",\"title\":\"Movie night\"}"; }
int main() {
	printf( "a member invites the room; only members hear it\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C );
		std::string room = A.node->CreateGroup( "trio", { B.Key(), C.Key() } ); A.node->SendText( room, "x" ); Settle( h, { &A, &B, &C }, 30 );
		CHECK( A.node->SendWatch( room, OpenBody( 1 ) ) == 2, "reaches both online members" ); Settle( h, { &A, &B, &C }, 4 );
		CHECK( B.watches.size() == 1 && C.watches.size() == 1 && A.watches.empty(), "members hear it, the sender does not hear itself" );
		if ( !B.watches.empty() ) { Json j; CHECK( ParseJson( B.watches[0].body, j ) && j.str( "host" ) == "10.77.0.1" && j.num( "port" ) == 8999 && B.watches[0].from == A.Key() && B.watches[0].room == room, "address, sender and room arrive intact" ); }
		CHECK( A.node->SendWatch( room, "{\"op\":\"close\",\"ctr\":2}" ) == 2 ); Settle( h, { &A, &B, &C }, 4 ); CHECK( B.watches.size() == 2 && Has( B.watches[1].body, "close" ), "closing is announced too" );
		CHECK( A.node->SendWatch( room, "{\"op\":\"evil\",\"ctr\":3}" ) == 0, "unknown operation is not sent" ); CHECK( A.node->SendWatch( room, "not json" ) == 0 ); CHECK( A.node->SendWatch( room, "[1]" ) == 0 );
		CHECK( A.node->SendWatch( room, "{\"op\":\"open\",\"ctr\":4,\"pad\":\"" + std::string( 3000, 'x' ) + "\"}" ) == 0, "oversized is not sent" ); CHECK( A.node->SendWatch( "g-nonexistent", OpenBody( 5 ) ) == 0, "unknown room" );
		B.watches.clear(); B.node->SendWatch( room, OpenBody( 1, "10.77.0.2" ) ); Settle( h, { &A, &B, &C }, 4 ); CHECK( A.watches.size() == 1 && C.watches.size() >= 1, "every member can host" );
		B.Stop(); Settle( h, { &A, &C }, 6 ); CHECK( A.node->SendWatch( room, OpenBody( 10 ) ) == 1, "an offline member is simply not reached" );
	}
	printf( "hostile announcements\n" );
	{
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); Raw R( h ); Raw S( h ); S.addr = "rawS"; A.Start(); B.Start(); Know( A, B );
		std::string g = A.node->CreateGroup( "g", { B.Key(), R.id.PublicHex() } ); Settle( h, { &A, &B }, 6 ); CHECK( R.Handshake( "A" ) ); Settle( h, { &A, &B }, 2 ); int ctr = 1;
		auto send = [&]( Raw &who, const std::string &room, const std::string &body, int64_t tsDelta = 0 ) { Envelope e = who.MakeEnv( "watch", room, body, who.id, "w" + std::to_string( ctr++ ) ); if ( tsDelta ) { e.ts += tsDelta; SignEnvelope( who.id, e ); } who.SendJson( EncodeEnvelope( e ) ); Settle( h, { &A, &B }, 1 ); };
		size_t n0 = A.watches.size(); send( R, g, OpenBody( 1, "10.77.0.9" ) ); CHECK( A.watches.size() == n0 + 1, "a member's announcement is accepted" );
		send( R, g, OpenBody( 1, "10.77.0.9" ) ); CHECK( A.watches.size() == n0 + 1, "the same counter again is a replay" ); send( R, g, OpenBody( 0 ) ); CHECK( A.watches.size() == n0 + 1, "an older counter is ignored" );
		send( R, g, OpenBody( 2, "10.77.0.9" ), -120000 ); CHECK( A.watches.size() == n0 + 1, "an old timestamp is stale" ); send( R, g, OpenBody( 3, "10.77.0.9" ), 120000 ); CHECK( A.watches.size() == n0 + 1, "a timestamp from the future is refused" );
		send( R, g, OpenBody( 4, "", 8999 ) ); CHECK( A.watches.size() == n0 + 1, "no host" ); send( R, g, OpenBody( 5, "10.77.0.9", 0 ) ); CHECK( A.watches.size() == n0 + 1, "port 0" ); send( R, g, OpenBody( 6, "10.77.0.9", 70000 ) ); CHECK( A.watches.size() == n0 + 1, "port out of range" );
		send( R, g, OpenBody( 7, std::string( 100, 'h' ) ) ); CHECK( A.watches.size() == n0 + 1, "an absurd host" ); send( R, g, "{\"op\":\"boom\",\"ctr\":8}" ); CHECK( A.watches.size() == n0 + 1, "unknown op" );
		send( R, "g-0000000000000000", OpenBody( 9, "10.77.0.9" ) ); CHECK( A.watches.size() == n0 + 1, "a room we are not in" ); send( R, g, OpenBody( 20, "10.77.0.9" ) ); CHECK( A.watches.size() == n0 + 2, "and a good one still works afterwards" );
		// a stranger who authenticates as himself, but is not in the room
		CHECK( S.Handshake( "A" ) ); Settle( h, { &A, &B }, 2 ); size_t n1 = A.watches.size(); send( S, g, OpenBody( 1, "10.66.6.6" ) ); CHECK( A.watches.size() == n1, "a stranger cannot invite a room he is not in" );
	}
	printf( "\nsocial watch announcement test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}
