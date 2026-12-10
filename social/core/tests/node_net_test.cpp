// The shared network through real Nodes (signed envelopes, authenticated links, in-memory network): create, join by approval, rooms and chat that every PC
// keeps, the creator leaving and coming back at another address, hostile "net" envelopes. Reuses the hub and peers of call_test.cpp.
#define main call_test_main
#include "call_test.cpp"
#undef main
static size_t Count( Peer &p, const std::string &room ) { return p.node->NetMessages( room ).size(); }
static bool Join( MemHub &h, Peer &admin, Peer &j, std::initializer_list<Peer *> all, Role r = Role::Member ) { std::string err; if ( !j.node->NetJoin( admin.node->NetInfo().netId, err ) ) return false; Settle( h, all, 15 ); if ( !admin.node->NetApprove( j.Key(), r, err ) ) { printf( "approve: %s\n", err.c_str() ); return false; } Settle( h, all, 25 ); return j.node->NetInfo().active; }
int main() {
	std::string err, room, id;
	{ printf( "three PCs: create, join, rooms, messages\n" );
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ), C( h, "C", t.s( "C" ) ); A.Start(); B.Start(); C.Start(); Know( A, B ); Know( A, C ); Know( B, C );
		CHECK( A.node->NetCreate( "movie club", err ), "%s", err.c_str() ); CHECK( A.node->NetInfo().myRole == Role::Owner );
		A.node->SetPeerAddress( B.Key(), B.addr ); Settle( h, { &A, &B, &C }, 10 ); CHECK( Join( h, A, B, { &A, &B, &C } ), "B joins" ); CHECK( Join( h, A, C, { &A, &B, &C } ), "C joins" );
		CHECK( A.node->NetInfo().members.size() == 3 && B.node->NetInfo().members.size() == 3 && C.node->NetInfo().members.size() == 3, "three members everywhere" ); CHECK( B.node->NetInfo().myRole == Role::Member );
		CHECK( A.node->NetCreateRoom( "general", "", false, room, err ) ); Settle( h, { &A, &B, &C }, 15 ); CHECK( C.node->NetInfo().rooms.size() == 1 );
		CHECK( B.node->NetSend( room, "hello from b", id, err ) && C.node->NetSend( room, "hello from c", id, err ) ); Settle( h, { &A, &B, &C }, 15 ); CHECK( Count( A, room ) == 2 && Count( B, room ) == 2 && Count( C, room ) == 2 );
		CHECK( A.netEvents > 0 && B.netEvents > 0, "the UI is told when the network changes" );
		std::string coord = A.node->NetInfo().coordinator; CHECK( !coord.empty() && coord == B.node->NetInfo().coordinator && coord == C.node->NetInfo().coordinator, "one coordinator everywhere" );
		printf( "the creator goes offline; the others carry on; he comes back\n" );
		A.Stop(); Settle( h, { &B, &C }, 25 ); CHECK( B.node->NetInfo().coordinator == C.node->NetInfo().coordinator && B.node->NetInfo().coordinator != A.Key() && !B.node->NetInfo().coordinator.empty(), "B and C coordinate without A" );
		CHECK( B.node->NetSend( room, "while a is away", id, err ) && C.node->NetCreateRoom( "side", "", false, err, err ) ); Settle( h, { &B, &C }, 15 ); CHECK( Count( C, room ) == 3, "messages still flow" );
		A.addr = "A2"; h.SetUp( "A2", true ); A.Restart(); Know( A, B ); Know( A, C ); Settle( h, { &A, &B, &C }, 40 );
		CHECK( A.node->NetInfo().active && A.node->NetInfo().members.size() == 3, "A reloads its copy from disk and is still the same member" ); CHECK( Count( A, room ) == 3 && A.node->NetInfo().rooms.size() == 2, "and caught up on what happened while away" );
		CHECK( A.node->NetInfo().coordinator == B.node->NetInfo().coordinator, "one coordinator again" ); }
	{ printf( "hostile envelopes\n" );
		Tmp t; MemHub h; Peer A( h, "A", t.s( "A" ) ), B( h, "B", t.s( "B" ) ); Raw R( h ); A.Start(); B.Start(); Know( A, B ); A.node->NetCreate( "net", err ); Settle( h, { &A, &B }, 10 ); Join( h, A, B, { &A, &B } );
		CHECK( R.Handshake( "A" ) ); Settle( h, { &A, &B }, 4 ); size_t before = A.node->NetInfo().events;
		NetEvent fake; std::string body = "{\"op\":\"ev\",\"net\":\"" + A.node->NetInfo().netId + "\",\"events\":[\"{}\",\"x\"]}"; Envelope e = R.MakeEnv( "net", "", body, R.id, "n1" ); R.SendJson( EncodeEnvelope( e ) ); Settle( h, { &A, &B }, 4 );
		CHECK( A.node->NetInfo().events == before, "junk events from a stranger change nothing" ); std::string jr = "{\"op\":\"joinreq\",\"net\":\"" + A.node->NetInfo().netId + "\",\"name\":\"mallory\"}"; R.SendJson( EncodeEnvelope( R.MakeEnv( "net", "", jr, R.id, "n2" ) ) ); Settle( h, { &A, &B }, 4 );
		CHECK( A.node->NetInfo().joinRequests.size() == 1 && B.node->NetInfo().joinRequests.empty(), "a stranger can only ask; the owner sees it, nothing is granted" ); CHECK( A.node->NetInfo().members.size() == 2 ); }
	printf( "\nnode network test: %d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}
