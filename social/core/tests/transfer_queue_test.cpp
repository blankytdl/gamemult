#include "../transfer_queue.h"
#include "../settings_schema.h"
#include <cstdio>
using namespace gl; using namespace gl::social::core;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
int main() {
	int64_t t = 1000; Clock clk = [&] { return t; };
	{ TokenBucket b( clk ); CHECK( b.Available() > ( INT64_C( 1 ) << 40 ) && b.Take( 5000 ) == 5000, "unlimited" ); b.SetRate( 100000 ); CHECK( b.Available() == 0, "a new cap starts empty: no burst past the cap" ); t += 500; CHECK( b.Available() == 50000 ); CHECK( b.Take( 80000 ) == 50000 && b.Available() == 0 ); t += 10000; CHECK( b.Available() == 100000, "burst is limited to one second" );
	  b.SetRate( 1000 ); t += 100000; CHECK( b.Available() == 16384, "tiny cap still gets a 16 KB burst floor" ); b.SetRate( 0 ); CHECK( b.Available() > 0 ); }
	{ TokenBucket b( clk ); b.SetRate( 1000 ); t += 1000; b.Charge( 10 * 1000 * 1000 ); CHECK( b.Available() == 0, "debt" ); t += 5000; CHECK( b.Available() == 0, "still repaying" ); t += 100000; CHECK( b.Available() > 0, "debt is bounded, bulk recovers" ); }
	// ---- WIP12e: node wiring helpers
	{ TransferQueue q( clk, 1 ); auto d1 = q.Add( "d1", false, 1000 ), d2 = q.Add( "d2", false, 1000 ), u = q.Add( "u", true, 1000 ); auto s = q.StartReady();
	  CHECK( s.size() == 2 && q.Find( d1 )->state == QState::Active && q.Find( d2 )->state == QState::Queued && q.Find( u )->state == QState::Active, "maxActive limits downloads only; an upload starts at once" );
	  q.SetMaxActive( 2 ); CHECK( q.StartReady().size() == 1 && q.Find( d2 )->state == QState::Active, "raising the limit starts the next download" );
	  auto r = q.AddActive( "restored", false, 500 ); CHECK( r && q.Find( r )->state == QState::Active, "AddActive ignores maxActive (a transfer restored after a restart)" );
	  CHECK( q.AllowBytes( d1 ) > ( INT64_C( 1 ) << 40 ) && q.AllowBytes( 9999 ) == 0 && q.AllowBytes( d1 ) > 0, "unlimited allows; unknown item does not" );
	  q.SetGlobalCap( 100000 ); CHECK( q.AllowBytes( d1 ) == 0, "a new global cap starts empty" ); t += 1000; CHECK( q.AllowBytes( d1 ) == 100000 );
	  q.Debit( d1, 262144 ); CHECK( q.AllowBytes( d1 ) == 0 && q.AllowBytes( d2 ) == 0, "one piece overshoots; every item waits (the global cap is shared)" ); t += 1000; CHECK( q.AllowBytes( d1 ) == 0, "still repaying the overshoot" ); t += 1000; CHECK( q.AllowBytes( d1 ) > 0, "average rate honoured" );
	  q.SetGlobalCap( 0 ); q.SetCap( d2, 50000 ); t += 10000; q.Debit( d2, 300000 ); CHECK( q.AllowBytes( d2 ) == 0 && q.AllowBytes( d1 ) > 0, "a per-transfer cap holds back only that transfer" );
	  t += 100000; q.NoteRealtime( 100 ); CHECK( q.AllowBytes( d2 ) > 0 ); }
	// ---- queue basics
	{ TransferQueue q( clk, 2 ); auto a = q.Add( "a", false, 100 ), b = q.Add( "b", false, 100 ), c = q.Add( "c", false, 100, 5 ), d = q.Add( "d", false, 100 );
	  CHECK( q.Add( "neg", false, -1 ) == 0 ); auto s = q.StartReady(); CHECK( s.size() == 2 && s[0] == c && s[1] == a, "priority first, then FIFO; capped at maxActive" ); CHECK( q.ActiveCount() == 2 && q.StartReady().empty() );
	  CHECK( q.Pause( a ) && q.Find( a )->state == QState::Paused && q.ActiveCount() == 1, "pausing frees a slot" ); auto s2 = q.StartReady(); CHECK( s2.size() == 1 && s2[0] == b ); CHECK( !q.Resume( b ) && q.Resume( a ) && q.Find( a )->state == QState::Queued );
	  q.Progress( c, 60 ); CHECK( q.Find( c )->done == 60 && q.Find( c )->state == QState::Active ); q.Progress( c, 500 ); CHECK( q.Find( c )->state == QState::Done && q.Find( c )->done == 100, "progress clamps and completes" ); CHECK( !q.Complete( c ) && !q.Pause( c ) && !q.Cancel( c ) );
	  CHECK( q.Cancel( d ) && !q.Cancel( d ) && q.Retry( d ) && q.Find( d )->state == QState::Queued, "cancel, then retry" ); CHECK( !q.Retry( a ) && !q.Pause( 999 ) );
	  q.SetPriority( d, 50 ); CHECK( q.Find( d )->priority == 50 ); q.SetPriority( d, 9999 ); CHECK( q.Find( d )->priority == 100 ); q.ClearFinished(); CHECK( !q.Find( c ) && q.Find( a ) ); }
	// ---- failure / backoff
	{ t = 0; TransferQueue q( clk, 1 ); auto a = q.Add( "a", false, 100 ); q.StartReady();
	  CHECK( q.Fail( a, "net", true ) && q.Find( a )->state == QState::Queued && q.Find( a )->nextTryMs == 1000 ); CHECK( q.StartReady().empty(), "backoff respected" ); t = 1000; CHECK( q.StartReady().size() == 1 );
	  q.Fail( a, "net", true ); CHECK( q.Find( a )->nextTryMs == t + 2000 ); t += 2000; q.StartReady(); q.Fail( a, "net", true ); CHECK( q.Find( a )->nextTryMs == t + 4000 ); t += 4000; q.StartReady();
	  q.Fail( a, "net", true ); CHECK( q.Find( a )->state == QState::Failed && q.Find( a )->error == "net", "after maxRetries it fails for good" ); CHECK( q.Retry( a ) && q.Find( a )->retries == 0 );
	  q.StartReady(); CHECK( q.Fail( a, "disk full", false ) && q.Find( a )->state == QState::Failed, "non-retryable fails at once" ); CHECK( !q.Fail( a, "x", true ), "only an active item can fail" ); }
	// ---- bandwidth: per-transfer cap, global cap, voice > share > bulk
	{ t = 0; TransferQueue q( clk, 3 ); auto a = q.Add( "a", false, 10000000 ), b = q.Add( "b", false, 10000000 ); q.StartReady();
	  CHECK( q.Grant( a, 4096 ) == 4096, "no caps: granted in full" ); CHECK( q.Grant( 999, 10 ) == 0 ); q.Progress( a, 4096 );
	  q.SetCap( a, 10000 ); t += 1000; CHECK( q.Grant( a, 1 << 20 ) == 10000, "per-transfer cap" ); CHECK( q.Grant( b, 1 << 20 ) == 1 << 20, "other transfers are unaffected" ); CHECK( q.Grant( a, 100 ) == 0, "nothing left until time passes" );
	  q.SetCap( a, 0 ); CHECK( q.Grant( a, 1000 ) == 1000, "cap removed" );
	  q.SetGlobalCap( 100000 ); t += 1000; CHECK( q.Grant( a, 1 << 20 ) == 100000 && q.Grant( b, 1 << 20 ) == 0, "the global cap is shared by all bulk transfers" );
	  t += 1000; q.NoteRealtime( 60000 ); CHECK( q.Grant( a, 1 << 20 ) == 40000, "voice/share traffic is charged first: bulk gets the rest" ); t += 1000; q.NoteRealtime( 250000 ); CHECK( q.Grant( a, 1 << 20 ) == 0, "realtime above the cap starves bulk, never the reverse" );
	  q.Pause( a ); t += 100000; CHECK( q.Grant( a, 100 ) == 0, "a paused transfer gets nothing" ); }
	// ---- persistence
	{ t = 0; TransferQueue q( clk, 2 ); auto a = q.Add( "a\"x", true, 500, 3 ), b = q.Add( "b", false, 800 ), c = q.Add( "c", false, 10 ), d = q.Add( "d", false, 10 ); q.StartReady(); q.Progress( a, 200 ); q.SetCap( a, 2048 ); q.Pause( c ); q.Fail( b, "boom", false ); q.StartReady(); q.Complete( d ); q.Cancel( d );
	  std::string text = SerializeSettings( q.ToJson() ); Json j; CHECK( ParseJson( text, j ) ); TransferQueue r( clk, 2 ); CHECK( r.FromJson( j ) ); auto its = r.Items(); CHECK( its.size() == 3, "finished items are not persisted" );
	  CHECK( r.Find( a ) && r.Find( a )->state == QState::Queued && r.Find( a )->done == 200 && r.Find( a )->capBps == 2048 && r.Find( a )->name == "a\"x" && r.Find( a )->upload && r.Find( a )->priority == 3, "an interrupted transfer resumes from where it was" ); CHECK( r.Find( b )->state == QState::Failed && r.Find( b )->error == "boom" && r.Find( c )->state == QState::Paused );
	  CHECK( r.Add( "new", false, 1 ) > d, "ids never repeat" ); }
	for ( const char *bad : { "[]", "{}", R"({"items":5})", R"({"items":[5]})", R"({"items":[{"id":0,"size":1,"done":0,"state":"queued"}]})", R"({"items":[{"id":1,"size":1,"done":2,"state":"queued"}]})", R"({"items":[{"id":1,"size":-1,"done":0,"state":"queued"}]})", R"({"items":[{"id":1,"size":1,"done":0,"state":"weird"}]})", R"({"items":[{"id":1,"size":1,"done":0,"state":"queued"},{"id":1,"size":1,"done":0,"state":"queued"}]})", R"({"items":[{"id":1.5,"size":1,"done":0,"state":"queued"}]})" } ) {
		Json j; ParseJson( bad, j ); TransferQueue r( clk ); auto keep = r.Add( "keep", false, 1 ); CHECK( !r.FromJson( j ) && r.Find( keep ), "invalid saved queue rejected, queue unchanged" ); }
	{ TransferQueue q( clk ); uint64_t last = 1; for ( int i = 0; i < 10005; ++i ) last = q.Add( "x", false, 1 ); CHECK( last == 0 && q.Items().size() == 10000, "queue size bounded" ); }
	std::printf( "transfer_queue_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}
