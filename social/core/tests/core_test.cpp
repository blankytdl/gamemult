// Tests for the chat/file core: piece maps, manifests, the verified resumable cache, the torrent-style transfer (with a simulated
// network of peers coming and going), frames, signed envelopes and the local chat history. All on temp files, nothing on the network.
#include "../blobstore.h"
#include "../chatstore.h"
#include "../proto.h"
#include "../service_link.h"
#include "../transfer.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
#include <random>
using namespace gl; using namespace gl::social::core; namespace fs = std::filesystem;
static int g_fail = 0, g_checks = 0;
#define CHECK(c, ...) do { g_checks++; if ( !( c ) ) { g_fail++; printf( "  FAIL %s:%d: %s  ", __FILE__, __LINE__, #c ); printf( " " __VA_ARGS__ ); printf( "\n" ); } } while ( 0 )
static bool Has( const std::string &s, const char *sub ) { return s.find( sub ) != std::string::npos; }
struct Tmp { fs::path d; Tmp() { std::mt19937_64 g( std::random_device{}() ); d = fs::temp_directory_path() / ( "gl_social_" + std::to_string( g() ) ); fs::create_directories( d ); } ~Tmp() { std::error_code ec; fs::remove_all( d, ec ); } std::string s( const char *sub = "" ) const { return ( d / sub ).string(); } };
static std::string RandomData( size_t n, unsigned seed = 1 ) { std::mt19937 g( seed ); std::string s( n, '\0' ); for ( auto &c : s ) c = char( g() ); return s; }
static void WriteFile( const std::string &p, const std::string &d ) { std::ofstream f( p, std::ios::binary ); f << d; }
static std::string ReadFile( const std::string &p ) { std::ifstream f( p, std::ios::binary ); return std::string( ( std::istreambuf_iterator<char>( f ) ), {} ); }

// ---- a tiny simulated network: peers with a BlobStore each; requests are answered on the next step
struct SimPeer { std::string name; std::unique_ptr<BlobStore> store; std::unique_ptr<Seeder> seeder; std::unique_ptr<Transfer> dl; bool online = true; };
struct Net {
	Tmp tmp; Manifest m; std::map<std::string, std::unique_ptr<SimPeer>> peers; int64_t now = 1000; std::string corruptFrom; int served = 0; bool notify = true;   // notify: senders tell downloaders at once when they pause/resume (otherwise the downloader finds out from a refused request)
	SimPeer &Add( const std::string &n ) { auto p = std::make_unique<SimPeer>(); p->name = n; p->store = std::make_unique<BlobStore>( tmp.s( n.c_str() ) ); p->seeder = std::make_unique<Seeder>( *p->store ); auto &r = *p; peers[n] = std::move( p ); return r; }
	void Learn( SimPeer &d ) {   // tell the downloader what every online peer has
		for ( auto &kv : peers ) { SimPeer &o = *kv.second; if ( &o == &d ) continue; if ( o.online && o.store->Known( m.id ) ) { d.dl->PeerOnline( o.name, o.seeder->Have( m.id ) ); if ( notify ) { if ( o.seeder->IsPaused( m.id, d.name ) ) d.dl->PeerPaused( o.name ); else d.dl->PeerResumed( o.name ); } } else d.dl->PeerOffline( o.name ); }
	}
	// one round: every downloader asks, answers arrive
	int Step( int64_t dt = 100 ) {
		now += dt; int moved = 0;
		for ( auto &kv : peers ) { SimPeer &d = *kv.second; if ( !d.dl || !d.online ) continue; Learn( d );
			for ( auto &rq : d.dl->Pump( now ) ) { SimPeer &o = *peers[rq.peer]; std::string data, err;
				if ( !o.online || !o.seeder->Serve( m.id, rq.piece, d.name, data, err ) ) { if ( err == Seeder::kPaused ) d.dl->PeerPaused( rq.peer ); else d.dl->OnReject( rq.peer, rq.piece ); continue; }
				if ( rq.peer == corruptFrom ) data[0] ^= 0x55; served++; std::string e2; if ( d.dl->OnPiece( rq.peer, rq.piece, data, now, e2 ) ) moved++; } }
		return moved;
	}
};

int main() {
	printf( "PieceMap\n" );
	{
		PieceMap a( 10 ); CHECK( a.Count() == 0 && !a.Complete() && !a.Has( 3 ) ); a.Set( 3 ); a.Set( 3 ); a.Set( 9 ); a.Set( 10 ); a.Set( 99 ); CHECK( a.Count() == 2 && a.Has( 3 ) && a.Has( 9 ) && !a.Has( 10 ), "out of range ignored" );
		PieceMap b; CHECK( PieceMap::FromHex( a.ToHex(), 10, b ) && b.Count() == 2 && b.Has( 9 ) ); CHECK( a.ToHex().size() == 4 );
		CHECK( !PieceMap::FromHex( "00", 10, b ) && !PieceMap::FromHex( "zz00", 10, b ) && !PieceMap::FromHex( "00ff", 10, b ), "wrong length, not hex, or bits beyond the last piece" );
		PieceMap c( 8 ); c.SetAll(); CHECK( c.Complete() && c.ToHex() == "ff" ); PieceMap z( 0 ); CHECK( z.Complete() && z.ToHex().empty() );
	}
	printf( "SafeFileName\n" );
	{
		CHECK( SafeFileName( "report.pdf" ) == "report.pdf" && SafeFileName( "../../etc/passwd" ) == "_.._etc_passwd" && SafeFileName( "C:\\Windows\\x.exe" ) == "C__Windows_x.exe" );
		CHECK( SafeFileName( "CON" ) == "_CON" && SafeFileName( "nul.txt" ) == "_nul.txt" && SafeFileName( "com1.log" ) == "_com1.log" && SafeFileName( "console.txt" ) == "console.txt" );
		CHECK( SafeFileName( "  ..  " ) == "file" && SafeFileName( "" ) == "file" && SafeFileName( "name. . " ) == "name" && SafeFileName( "a\nb\tc" ) == "a_b_c" && SafeFileName( "what?.zip" ) == "what_.zip" );
		std::string lg = SafeFileName( std::string( 400, 'a' ) + ".mp4" ); CHECK( lg.size() == 120 && lg.substr( lg.size() - 4 ) == ".mp4", "long names keep the extension" );
	}
	printf( "Manifest\n" );
	{
		Tmp t; std::string data = RandomData( 700000 ); WriteFile( t.s( "f.bin" ), data ); Manifest m; std::string err;
		CHECK( BuildManifest( t.s( "f.bin" ), "movie.bin", m, err, 262144 ), "%s", err.c_str() ); CHECK( m.size == 700000 && m.pieces.size() == 3 && m.PieceLen( 0 ) == 262144 && m.PieceLen( 2 ) == 700000 - 2 * 262144 && m.PieceLen( 3 ) == 0 && m.id.size() == 64 );
		CHECK( m.pieces[0] == Sha256Hex( data.substr( 0, 262144 ) ) );
		Json j; CHECK( ParseJson( ManifestToJson( m ), j ) ); Manifest m2; CHECK( ManifestFromJson( j, m2, err ) && m2.id == m.id && m2.pieces == m.pieces && m2.name == "movie.bin", "%s", err.c_str() );
		Manifest big; WriteFile( t.s( "empty" ), "" ); CHECK( BuildManifest( t.s( "empty" ), "e", big, err ) && big.pieces.empty() && big.size == 0 ); CHECK( !BuildManifest( t.s( "nope" ), "x", big, err ) );
		// tampering is caught
		auto tamper = [&]( const std::string &from, const std::string &to ) { std::string s = ManifestToJson( m ); size_t p = s.find( from ); if ( p == std::string::npos ) return std::string( "?" ); s.replace( p, from.size(), to ); Json jj; Manifest mm; std::string e; if ( !ParseJson( s, jj ) ) return std::string( "unparsable" ); return ManifestFromJson( jj, mm, e ) ? std::string( "ACCEPTED" ) : e; };
		CHECK( Has( tamper( "movie.bin", "evil.exe" ), "id does not match" ), "renamed file keeps the old id: %s", tamper( "movie.bin", "evil.exe" ).c_str() ); CHECK( Has( tamper( "\"size\":700000", "\"size\":7" ), "piece count" ) ); CHECK( Has( tamper( "\"pieceSize\":262144", "\"pieceSize\":100" ), "bad piece size" ) );
		CHECK( Has( tamper( m.pieces[1], std::string( 64, 'g' ) ), "bad piece hash" ) ); CHECK( Has( tamper( "movie.bin", "../movie.bin" ), "bad file name" ), "path in name: %s", tamper( "movie.bin", "../movie.bin" ).c_str() );
		Json bad; ParseJson( "[1]", bad ); CHECK( !ManifestFromJson( bad, m2, err ) ); ParseJson( "{\"name\":\"a\",\"size\":-5,\"pieceSize\":262144,\"pieces\":[]}", bad ); CHECK( !ManifestFromJson( bad, m2, err ) && Has( err, "size" ) );
		// large files get bigger pieces so the manifest stays small
		Manifest lg; lg.size = 20ull << 30; uint32_t ps = 262144; while ( ( lg.size + ps - 1 ) / ps > kMaxPieces ) ps *= 2; CHECK( ps == ( 2u << 20 ) && ( lg.size + ps - 1 ) / ps <= kMaxPieces );
	}
	printf( "BlobStore: verified, resumable\n" );
	{
		Tmp t; std::string data = RandomData( 600000, 7 ); WriteFile( t.s( "src.bin" ), data ); Manifest m; std::string err; BuildManifest( t.s( "src.bin" ), "src.bin", m, err, 262144 );
		{ BlobStore s( t.s( "cache" ) ); CHECK( s.Open( m, err ) && s.Known( m.id ) && !s.IsComplete( m.id ) && s.Map( m.id ).Count() == 0 && s.BytesDone( m.id ) == 0, "%s", err.c_str() );
			CHECK( !s.WritePiece( m.id, 0, std::string( 262144, 'x' ), err ) && Has( err, "hash" ), "garbage is refused: %s", err.c_str() ); CHECK( s.Map( m.id ).Count() == 0 );
			CHECK( !s.WritePiece( m.id, 0, "short", err ) && Has( err, "length" ) ); CHECK( !s.WritePiece( m.id, 9, "x", err ) && Has( err, "no such piece" ) ); CHECK( !s.WritePiece( std::string( 64, 'a' ), 0, "x", err ) && Has( err, "unknown" ) );
			CHECK( s.WritePiece( m.id, 1, data.substr( 262144, 262144 ), err ), "%s", err.c_str() ); CHECK( s.WritePiece( m.id, 1, data.substr( 262144, 262144 ), err ), "duplicates are fine" ); CHECK( s.Map( m.id ).Count() == 1 && s.BytesDone( m.id ) == 262144 );
			std::string back; CHECK( s.ReadPiece( m.id, 1, back, err ) && back == data.substr( 262144, 262144 ) ); CHECK( !s.ReadPiece( m.id, 0, back, err ) && Has( err, "not available" ), "only pieces we have are served" ); }
		{ BlobStore s( t.s( "cache" ) ); CHECK( s.Open( m, err ) && s.Map( m.id ).Count() == 1 && s.Map( m.id ).Has( 1 ), "after a restart the progress is still there" ); std::string back;
			CHECK( s.WritePiece( m.id, 0, data.substr( 0, 262144 ), err ) && s.WritePiece( m.id, 2, data.substr( 524288 ), err ) && s.IsComplete( m.id ), "%s", err.c_str() ); CHECK( !fs::exists( t.s( "cache/" ) + m.id + ".part" ) && fs::exists( t.s( "cache/" ) + m.id + ".blob" ) && ReadFile( t.s( "cache/" ) + m.id + ".blob" ) == data );
			std::string out; CHECK( s.SaveTo( m.id, t.s( "downloads" ), out, err ) && ReadFile( out ) == data && fs::path( out ).filename() == "src.bin", "%s", err.c_str() ); std::string out2; CHECK( s.SaveTo( m.id, t.s( "downloads" ), out2, err ) && out2 != out && fs::path( out2 ).filename() == "src (1).bin", "never overwrites: %s", out2.c_str() );
			CHECK( s.CacheBytes() == 600000 ); s.Remove( m.id ); CHECK( !s.Known( m.id ) && !fs::exists( t.s( "cache/" ) + m.id + ".blob" ) && s.CacheBytes() == 0 ); }
		{ BlobStore s( t.s( "cache" ) ); std::string out; CHECK( !s.SaveTo( m.id, t.s( "downloads" ), out, err ) && Has( err, "not complete" ) ); }
	}
	printf( "BlobStore: sender side, changed files, damaged cache\n" );
	{
		Tmp t; std::string data = RandomData( 300000, 3 ); WriteFile( t.s( "orig.bin" ), data ); Manifest m; std::string err; BuildManifest( t.s( "orig.bin" ), "orig.bin", m, err, 262144 );
		BlobStore s( t.s( "cache" ) ); CHECK( s.AddSource( m, t.s( "orig.bin" ), err ) && s.IsComplete( m.id ) && s.Map( m.id ).Complete() && s.CacheBytes() == 0, "the sender's own file is not copied into the cache: %s", err.c_str() ); std::string back;
		CHECK( s.ReadPiece( m.id, 0, back, err ) && back == data.substr( 0, 262144 ) ); WriteFile( t.s( "orig.bin" ), RandomData( 300000, 99 ) ); CHECK( !s.ReadPiece( m.id, 0, back, err ) && Has( err, "changed" ), "a file edited after sending is never served: %s", err.c_str() );
		BlobStore s2( t.s( "cache" ) ); CHECK( s2.Open( m, err ) && s2.IsComplete( m.id ), "the source survives a restart" ); Manifest bad = m; bad.name = "other"; CHECK( !s2.AddSource( bad, t.s( "orig.bin" ), err ) && Has( err, "bad manifest" ), "id must match the contents" );
		// a map file that claims pieces whose data is gone is not trusted
		Manifest m3; WriteFile( t.s( "x.bin" ), RandomData( 100000, 5 ) ); BuildManifest( t.s( "x.bin" ), "x.bin", m3, err, 65536 ); { BlobStore a( t.s( "c2" ) ); a.Open( m3, err ); a.WritePiece( m3.id, 0, RandomData( 100000, 5 ).substr( 0, 65536 ), err ); }
		fs::remove( t.s( "c2/" ) + m3.id + ".part" ); { BlobStore a( t.s( "c2" ) ); CHECK( a.Open( m3, err ) && a.Map( m3.id ).Count() == 0, "map without its data is ignored" ); }
		{ std::ofstream( t.s( "c2/" ) + m3.id + ".map" ) << "ffff"; BlobStore a( t.s( "c2" ) ); CHECK( a.Open( m3, err ) && a.Map( m3.id ).Count() == 0, "garbage map is ignored" ); }
		Manifest empty; WriteFile( t.s( "e.bin" ), "" ); BuildManifest( t.s( "e.bin" ), "e.bin", empty, err ); BlobStore es( t.s( "c3" ) ); std::string o; CHECK( es.Open( empty, err ) && es.IsComplete( empty.id ) && es.SaveTo( empty.id, t.s( "dl" ), o, err ) && ReadFile( o ).empty(), "empty files work" );
	}

	printf( "Transfer: one seeder, one downloader, pause and resume\n" );
	{
		Net net; std::string data = RandomData( 2'000'000, 11 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 );
		auto &A = net.Add( "A" ); auto &B = net.Add( "B" ); CHECK( A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err ) ); B.dl = std::make_unique<Transfer>( *B.store, net.m );
		CHECK( B.dl->State() == TState::Idle ); CHECK( B.dl->Start( err ), "%s", err.c_str() ); CHECK( B.dl->State() == TState::Waiting, "started, nobody known yet" ); net.Step();
		CHECK( B.dl->State() == TState::Active || B.dl->BytesDone() > 0 ); CHECK( B.dl->Sources() == 1 );
		for ( int i = 0; i < 3; i++ ) net.Step(); uint64_t mid = B.dl->BytesDone(); CHECK( mid > 0 && mid < net.m.size, "partway: %llu", (unsigned long long)mid );
		CHECK( net.Step() > 0 ); B.dl->Pause(); CHECK( B.dl->State() == TState::Paused ); uint64_t at = B.dl->BytesDone(); CHECK( net.Step() == 0 && net.Step() == 0 && B.dl->BytesDone() == at, "nothing moves while paused" );
		B.dl->Resume(); CHECK( B.dl->State() == TState::Active ); int guard = 0; while ( B.dl->State() != TState::Done && guard++ < 200 ) net.Step(); CHECK( B.dl->State() == TState::Done && B.store->IsComplete( net.m.id ), "finished in %d steps", guard );
		std::string out; CHECK( B.store->SaveTo( net.m.id, net.tmp.s( "B_downloads" ), out, err ) && ReadFile( out ) == data, "bytes are identical" ); CHECK( net.Step() == 0 && B.dl->Pump( net.now ).empty() );
		// the sender pauses uploading
		auto &C = net.Add( "C" ); C.dl = std::make_unique<Transfer>( *C.store, net.m ); C.dl->Start( err ); A.seeder->Pause( net.m.id ); B.online = false; for ( int i = 0; i < 4; i++ ) net.Step(); CHECK( C.dl->BytesDone() == 0, "a paused sender serves nothing" ); CHECK( C.dl->State() == TState::PeerPaused, "and the downloader is told it is the sender who paused, not that something failed" );
		A.seeder->Resume( net.m.id ); guard = 0; while ( C.dl->State() != TState::Done && guard++ < 300 ) net.Step(); CHECK( C.dl->State() == TState::Done, "done after the sender resumed" );
	}
	printf( "Transfer: swarm, peers leaving and returning, restart\n" );
	{
		Net net; std::string data = RandomData( 3'000'000, 21 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); size_t N = net.m.PieceCount();
		auto &A = net.Add( "A" ); auto &B = net.Add( "B" ); auto &C = net.Add( "C" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		B.dl = std::make_unique<Transfer>( *B.store, net.m ); C.dl = std::make_unique<Transfer>( *C.store, net.m ); B.dl->Start( err ); C.dl->Start( err );
		// B and C both download from A, then A goes offline: they finish by trading pieces with each other
		for ( int i = 0; i < 4; i++ ) net.Step(); CHECK( B.dl->BytesDone() > 0 && C.dl->BytesDone() > 0 );
		CHECK( B.seeder->Have( net.m.id ).Count() > 0, "a downloader already serves what it has (torrent-style)" ); A.online = false;
		int guard = 0; bool progressed = false; while ( !( B.dl->State() == TState::Done && C.dl->State() == TState::Done ) && guard++ < 400 ) { if ( net.Step() > 0 ) progressed = true; if ( guard > 40 && !progressed ) break; }
		bool bothDone = B.dl->State() == TState::Done && C.dl->State() == TState::Done; CHECK( bothDone || ( B.dl->State() == TState::Waiting && C.dl->State() == TState::Waiting ), "either finished by trading, or honestly waiting" );
		if ( !bothDone ) { CHECK( B.dl->State() == TState::Waiting, "the missing pieces exist nowhere online" ); A.online = true; guard = 0; while ( !( B.dl->State() == TState::Done && C.dl->State() == TState::Done ) && guard++ < 400 ) net.Step(); CHECK( B.dl->State() == TState::Done && C.dl->State() == TState::Done, "A came back: resumed by itself" ); }
		for ( SimPeer *p : { &B, &C } ) { std::string out; CHECK( p->store->SaveTo( net.m.id, net.tmp.s( ( p->name + "_dl" ).c_str() ), out, err ) && ReadFile( out ) == data, "%s has identical bytes", p->name.c_str() ); }
		(void)N;
	}
	printf( "Transfer: waiting for the peer, then restart of the whole program\n" );
	{
		Net net; std::string data = RandomData( 1'000'000, 33 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); auto &A = net.Add( "A" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		auto &B = net.Add( "B" ); B.dl = std::make_unique<Transfer>( *B.store, net.m ); B.dl->Start( err ); for ( int i = 0; i < 3; i++ ) net.Step(); uint64_t part = B.dl->BytesDone(); CHECK( part > 0 && part < net.m.size );
		A.online = false; net.Step(); net.Step(); CHECK( B.dl->State() == TState::Waiting && B.dl->Sources() == 0, "the sender is offline: waiting, not failed" ); CHECK( B.dl->Pump( net.now ).empty() );
		// "restart": new store and transfer objects over the same folder
		B.dl.reset(); B.seeder.reset(); B.store = std::make_unique<BlobStore>( net.tmp.s( "B" ) ); B.seeder = std::make_unique<Seeder>( *B.store ); B.dl = std::make_unique<Transfer>( *B.store, net.m ); CHECK( B.dl->Start( err ) && B.dl->BytesDone() == part, "progress survived the restart: %llu vs %llu", (unsigned long long)B.dl->BytesDone(), (unsigned long long)part );
		A.online = true; int guard = 0; while ( B.dl->State() != TState::Done && guard++ < 200 ) net.Step(); CHECK( B.dl->State() == TState::Done ); std::string out; CHECK( B.store->SaveTo( net.m.id, net.tmp.s( "dl" ), out, err ) && ReadFile( out ) == data );
		// starting a finished file again is a no-op
		CHECK( B.dl->Start( err ) && B.dl->State() == TState::Done );
	}
	printf( "Transfer: bad peers\n" );
	{
		Net net; std::string data = RandomData( 1'000'000, 44 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); auto &A = net.Add( "A" ); auto &Evil = net.Add( "Evil" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err ); Evil.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		auto &B = net.Add( "B" ); B.dl = std::make_unique<Transfer>( *B.store, net.m ); B.dl->Start( err ); net.corruptFrom = "Evil"; int guard = 0; while ( B.dl->State() != TState::Done && guard++ < 300 ) net.Step();
		CHECK( B.dl->State() == TState::Done, "corrupt pieces from one peer never end up in the file" ); std::string out; CHECK( B.store->SaveTo( net.m.id, net.tmp.s( "dl" ), out, err ) && ReadFile( out ) == data, "and the result is still byte-identical" );
		// only an evil peer: after 3 strikes it is banned and nothing is accepted
		Net n2; WriteFile( n2.tmp.s( "f.bin" ), data ); BuildManifest( n2.tmp.s( "f.bin" ), "f.bin", n2.m, err, 65536 ); auto &E2 = n2.Add( "Evil" ); E2.store->AddSource( n2.m, n2.tmp.s( "f.bin" ), err ); auto &D = n2.Add( "D" ); D.dl = std::make_unique<Transfer>( *D.store, n2.m ); D.dl->Start( err ); n2.corruptFrom = "Evil";
		for ( int i = 0; i < 30; i++ ) n2.Step(); CHECK( D.dl->BytesDone() == 0 && D.dl->Sources() == 0 && D.dl->State() == TState::Waiting, "banned: %llu bytes, sources %d", (unsigned long long)D.dl->BytesDone(), D.dl->Sources() );
		// unrequested pieces are refused
		std::string e3; CHECK( !D.dl->OnPiece( "Stranger", 0, data.substr( 0, 65536 ), n2.now, e3 ) && Has( e3, "unrequested" ) );
		// requests that are never answered time out and cost the peer a strike
		Net n3; WriteFile( n3.tmp.s( "f.bin" ), data ); BuildManifest( n3.tmp.s( "f.bin" ), "f.bin", n3.m, err, 65536 ); auto &S = n3.Add( "Silent" ); S.store->AddSource( n3.m, n3.tmp.s( "f.bin" ), err ); auto &D3 = n3.Add( "D" ); D3.store->Open( n3.m, err ); Transfer t( *D3.store, n3.m ); t.Start( err ); t.PeerOnline( "Silent", S.seeder->Have( n3.m.id ) );
		auto r1 = t.Pump( 0 ); CHECK( r1.size() == 4 && t.Pump( 100 ).empty(), "at most 4 requests per peer: %zu", r1.size() ); auto r2 = t.Pump( 20000 ); CHECK( r2.size() == 4, "timed-out requests are asked again" ); t.Pump( 40000 ); t.Pump( 60000 ); CHECK( t.Pump( 80000 ).empty() && t.Sources() == 0, "a peer that never answers is dropped" );
		// "I do not have it"
		Net n4; WriteFile( n4.tmp.s( "f.bin" ), data ); BuildManifest( n4.tmp.s( "f.bin" ), "f.bin", n4.m, err, 65536 ); auto &P = n4.Add( "P" ); P.store->AddSource( n4.m, n4.tmp.s( "f.bin" ), err ); auto &D4 = n4.Add( "D" ); D4.store->Open( n4.m, err ); Transfer t4( *D4.store, n4.m ); t4.Start( err ); t4.PeerOnline( "P", P.seeder->Have( n4.m.id ) );
		auto q = t4.Pump( 0 ); CHECK( !q.empty() ); t4.OnReject( "P", q[0].piece ); for ( auto &x : t4.Pump( 1 ) ) CHECK( x.piece != q[0].piece, "a rejected piece is not asked of the same peer again" );
	}
	printf( "Transfer: rarest first, spread over peers, speed\n" );
	{
		Tmp t; std::string err; Manifest m; std::string data = RandomData( 65536 * 8, 5 ); WriteFile( t.s( "f.bin" ), data ); BuildManifest( t.s( "f.bin" ), "f.bin", m, err, 65536 ); BlobStore s( t.s( "c" ) ); Transfer tr( s, m ); tr.Start( err );
		PieceMap p1( 8 ), p2( 8 ); for ( int i = 0; i < 8; i++ ) p1.Set( i ); p2.Set( 5 ); p2.Set( 6 ); tr.PeerOnline( "full", p1 ); tr.PeerOnline( "part", p2 ); auto r = tr.Pump( 0 ); CHECK( r.size() == 6, "full takes 4 (its cap), part can only take its 2 pieces: %zu", r.size() );
		int toPart = 0, toFull = 0; for ( auto &x : r ) ( x.peer == "part" ? toPart : toFull )++; CHECK( toPart == 2 && toFull == 4, "rarest pieces first, then the other peer: part %d full %d", toPart, toFull );
		Transfer lim( s, m, TransferOptions{ 3, 4, 3, 15000 } ); lim.Start( err ); lim.PeerOnline( "full", p1 ); CHECK( lim.Pump( 0 ).size() == 3, "maxInflight is respected" );
		Net n; WriteFile( n.tmp.s( "f.bin" ), data ); BuildManifest( n.tmp.s( "f.bin" ), "f.bin", n.m, err, 65536 ); auto &A = n.Add( "A" ); A.store->AddSource( n.m, n.tmp.s( "f.bin" ), err ); auto &B = n.Add( "B" ); B.dl = std::make_unique<Transfer>( *B.store, n.m ); B.dl->Start( err ); n.Step(); n.Step(); CHECK( B.dl->SpeedBps( n.now ) > 0, "speed is reported" ); CHECK( B.dl->SpeedBps( n.now + 60000 ) == 0, "and drops to zero when nothing arrives" );
	}

	printf( "Downloads start only with a click\n" );
	{
		Net net; std::string data = RandomData( 800'000, 61 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); auto &A = net.Add( "A" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		auto &B = net.Add( "B" ); B.dl = std::make_unique<Transfer>( *B.store, net.m );   // the offer arrived; nobody clicked
		for ( int i = 0; i < 10; i++ ) net.Step(); CHECK( B.dl->State() == TState::Idle && B.dl->BytesDone() == 0 && net.served == 0, "an offer alone requests nothing" );
		CHECK( !B.store->Known( net.m.id ) && !fs::exists( net.tmp.s( "B/" ) + net.m.id + ".part" ), "and writes nothing to the disk" ); CHECK( B.dl->Pump( net.now ).empty() );
		B.dl->Pause(); B.dl->Resume(); for ( int i = 0; i < 3; i++ ) net.Step(); CHECK( B.dl->State() == TState::Idle && net.served == 0, "pause/resume on an offer does not start it" );
		CHECK( B.dl->Start( err ) ); net.Step(); CHECK( net.served > 0 && B.dl->BytesDone() > 0, "the click starts it" );
	}
	printf( "Upload pause: per file, per person, learned from a refusal\n" );
	{
		Net net; std::string data = RandomData( 1'500'000, 71 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); auto &A = net.Add( "A" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		auto &B = net.Add( "B" ); auto &C = net.Add( "C" ); B.dl = std::make_unique<Transfer>( *B.store, net.m ); C.dl = std::make_unique<Transfer>( *C.store, net.m ); B.dl->Start( err ); C.dl->Start( err );
		A.seeder->PausePeer( net.m.id, "B" ); net.Step();
		CHECK( B.dl->BytesDone() == 0 && B.dl->State() == TState::PeerPaused, "A paused sending to B only: B waits, told why" ); CHECK( C.dl->BytesDone() > 0, "C is not affected" );
		// B may still trade with C once C has pieces; with the original sender paused for B, B's progress comes from C only
		int guard = 0; while ( C.dl->State() != TState::Done && guard++ < 300 ) net.Step(); CHECK( C.dl->State() == TState::Done );
		for ( int i = 0; i < 40 && B.dl->State() != TState::Done; i++ ) net.Step(); CHECK( B.dl->State() == TState::Done, "B still finishes from C, who has it all now (swarm)" );
	}
	{
		Net net; net.notify = false; std::string data = RandomData( 900'000, 72 ); WriteFile( net.tmp.s( "f.bin" ), data ); std::string err; BuildManifest( net.tmp.s( "f.bin" ), "f.bin", net.m, err, 65536 ); auto &A = net.Add( "A" ); A.store->AddSource( net.m, net.tmp.s( "f.bin" ), err );
		auto &B = net.Add( "B" ); B.dl = std::make_unique<Transfer>( *B.store, net.m ); B.dl->Start( err ); net.Step(); net.Step(); uint64_t got = B.dl->BytesDone(); CHECK( got > 0 );
		A.seeder->Pause( net.m.id ); for ( int i = 0; i < 60; i++ ) net.Step();   // many refusals: must never count as strikes
		CHECK( B.dl->State() == TState::PeerPaused && B.dl->BytesDone() == got, "learned from the refused requests alone" );
		A.seeder->Resume( net.m.id ); B.dl->PeerResumed( "A" ); int guard = 0; while ( B.dl->State() != TState::Done && guard++ < 200 ) net.Step(); CHECK( B.dl->State() == TState::Done, "the sender resumed: the download continues without anyone touching it, the peer was never banned" );
		// my own pause is a different thing from the sender's
		Net n2; WriteFile( n2.tmp.s( "f.bin" ), data ); BuildManifest( n2.tmp.s( "f.bin" ), "f.bin", n2.m, err, 65536 ); auto &A2 = n2.Add( "A" ); A2.store->AddSource( n2.m, n2.tmp.s( "f.bin" ), err ); auto &B2 = n2.Add( "B" ); B2.dl = std::make_unique<Transfer>( *B2.store, n2.m ); B2.dl->Start( err ); n2.Step();
		A2.seeder->Pause( n2.m.id ); n2.Step(); n2.Step(); CHECK( B2.dl->State() == TState::PeerPaused ); B2.dl->Pause(); CHECK( B2.dl->State() == TState::Paused, "if I paused too, it says Paused (mine)" ); B2.dl->Resume(); CHECK( B2.dl->State() == TState::PeerPaused );
		// a sender can resume per person after pausing the whole file
		A2.seeder->Resume( n2.m.id ); A2.seeder->PausePeer( n2.m.id, "B" ); CHECK( A2.seeder->IsPaused( n2.m.id, "B" ) && !A2.seeder->IsPaused( n2.m.id, "Z" ) ); A2.seeder->ResumePeer( n2.m.id, "B" ); CHECK( !A2.seeder->IsPaused( n2.m.id, "B" ) );
	}
	printf( "file control messages\n" );
	{
		std::string id( 64, 'c' ), err; FileCtl c, d; c.kind = "have"; c.id = id; c.mapHex = "ff00"; CHECK( DecodeFileCtl( EncodeFileCtl( c ), d, err ) && d.kind == "have" && d.mapHex == "ff00" && d.id == id, "%s", err.c_str() );
		c = FileCtl(); c.kind = "req"; c.id = id; c.piece = 42; CHECK( DecodeFileCtl( EncodeFileCtl( c ), d, err ) && d.kind == "req" && d.piece == 42 ); c.kind = "rej"; c.why = "paused"; CHECK( DecodeFileCtl( EncodeFileCtl( c ), d, err ) && d.why == "paused" && d.piece == 42 );
		c = FileCtl(); c.kind = "state"; c.id = id; c.paused = true; CHECK( DecodeFileCtl( EncodeFileCtl( c ), d, err ) && d.paused ); c.paused = false; CHECK( DecodeFileCtl( EncodeFileCtl( c ), d, err ) && !d.paused );
		CHECK( !DecodeFileCtl( "{\"k\":\"req\",\"id\":\"short\",\"i\":1}", d, err ) && !DecodeFileCtl( "{\"k\":\"req\",\"id\":\"" + id + "\",\"i\":-1}", d, err ) && !DecodeFileCtl( "{\"k\":\"rej\",\"id\":\"" + id + "\",\"i\":1,\"why\":\"because\"}", d, err ) && !DecodeFileCtl( "{\"k\":\"evil\",\"id\":\"" + id + "\"}", d, err ) && !DecodeFileCtl( "{\"k\":\"state\",\"id\":\"" + id + "\"}", d, err ) && !DecodeFileCtl( "junk", d, err ) && !DecodeFileCtl( "{\"k\":\"req\",\"id\":\"" + std::string( 64, 'Z' ) + "\",\"i\":1}", d, err ), "malformed control messages" );
	}
	printf( "frames\n" );
	{
		std::string f1 = EncodeFrame( FrameKind::Json, "{\"a\":1}" ), f2 = EncodeFrame( FrameKind::Piece, EncodePiece( std::string( 64, 'a' ), 7, "DATA" ) ); std::string all = f1 + f2; FrameReader r; std::vector<FrameReader::Frame> out;
		for ( char c : all ) CHECK( r.Feed( &c, 1, out ), "byte by byte" ); CHECK( out.size() == 2 && out[0].kind == FrameKind::Json && out[0].payload == "{\"a\":1}" && out[1].kind == FrameKind::Piece );
		std::string id, data; uint32_t idx; CHECK( DecodePiece( out[1].payload, id, idx, data ) && id == std::string( 64, 'a' ) && idx == 7 && data == "DATA" );
		FrameReader r2; std::vector<FrameReader::Frame> o2; CHECK( r2.Feed( all.data(), all.size(), o2 ) && o2.size() == 2, "both at once" );
		FrameReader r3; std::vector<FrameReader::Frame> o3; std::string huge; huge += char( 0x7f ); huge += char( 0xff ); huge += char( 0xff ); huge += char( 0xff ); huge += char( 1 ); CHECK( !r3.Feed( huge.data(), huge.size(), o3 ), "absurd length drops the connection" );
		FrameReader r4; std::string zero( 5, '\0' ); CHECK( !r4.Feed( zero.data(), zero.size(), o3 ), "zero length" ); FrameReader r5; std::string unk = EncodeFrame( FrameKind( 9 ), "x" ); CHECK( !r5.Feed( unk.data(), unk.size(), o3 ), "unknown kind" );
		FrameReader r6; std::string part = f1.substr( 0, 3 ); CHECK( r6.Feed( part.data(), part.size(), o3 ) ); CHECK( !DecodePiece( "", id, idx, data ) && !DecodePiece( "x", id, idx, data ) && !DecodePiece( std::string( 1, char( 64 ) ) + std::string( 64, 'Z' ) + "abcd", id, idx, data ), "bad piece frames" );
		std::string big( kMaxFrame, 'x' ); FrameReader r7; std::string bf = EncodeFrame( FrameKind::Json, big ); std::vector<FrameReader::Frame> o7; CHECK( r7.Feed( bf.data(), bf.size(), o7 ) && o7.size() == 1, "the largest legal frame passes" );
	}
	printf( "signed envelopes\n" );
	{
		Identity alice, bob; alice.CreateEphemeral(); bob.CreateEphemeral(); Envelope e; e.type = "msg"; e.room = "room1"; e.id = "m-1"; e.ts = 1'000'000; e.body = "{\"text\":\"hello \\\"world\\\"\"}"; CHECK( SignEnvelope( alice, e ) && e.from == alice.PublicHex() && e.sig.size() == 128 );
		CHECK( VerifyEnvelope( e, 1'000'500, 60'000 ) && VerifyEnvelope( e, 0, -1 ), "valid, and the clock is not checked for stored history" );
		auto altered = [&]( auto f ) { Envelope x = e; f( x ); return VerifyEnvelope( x, 1'000'500, 60'000 ); };
		CHECK( !altered( []( Envelope &x ) { x.body += " "; } ) && !altered( []( Envelope &x ) { x.room = "other"; } ) && !altered( []( Envelope &x ) { x.id = "m-2"; } ) && !altered( []( Envelope &x ) { x.type = "ack"; } ) && !altered( []( Envelope &x ) { x.ts++; } ) && !altered( [&]( Envelope &x ) { x.from = bob.PublicHex(); } ), "any change breaks the signature" );
		CHECK( !altered( []( Envelope &x ) { x.sig = std::string( 128, '0' ); } ) && !altered( []( Envelope &x ) { x.sig.clear(); } ) && !altered( []( Envelope &x ) { x.from = "abc"; } ), "bad signatures and keys" );
		CHECK( !VerifyEnvelope( e, 1'000'000 + 3'600'000, 60'000 ) && !VerifyEnvelope( e, 1'000'000 - 3'600'000, 60'000 ), "stale and future messages are refused when live" );
		Envelope d; std::string err; CHECK( DecodeEnvelope( EncodeEnvelope( e ), d, err ) && d.type == e.type && d.room == e.room && d.id == e.id && d.from == e.from && d.ts == e.ts && d.body == e.body && d.sig == e.sig, "%s", err.c_str() ); CHECK( VerifyEnvelope( d, 1'000'500, 60'000 ), "survives encoding" );
		CHECK( !DecodeEnvelope( "nope", d, err ) && !DecodeEnvelope( "{\"v\":2}", d, err ) && !DecodeEnvelope( "{\"v\":1,\"type\":\"\",\"id\":\"x\"}", d, err ) && !DecodeEnvelope( "{\"v\":1,\"type\":\"msg\",\"id\":\"\"}", d, err ) && !DecodeEnvelope( "{\"v\":1,\"type\":\"msg\",\"id\":\"" + std::string( 200, 'a' ) + "\"}", d, err ), "malformed envelopes" );
	}
	printf( "chat store\n" );
	{
		Tmp t; StoredMsg a; a.id = "1"; a.room = "r"; a.from = "key"; a.fromName = "Maya \"M\"\nOrtiz"; a.text = "héllo\nsecond line \\ \"q\""; a.ts = 2000; a.deliv = Deliv::Sending; a.outgoing = true; StoredMsg b = a; b.id = "2"; b.ts = 1000; b.outgoing = false; b.text = "earlier"; b.manifestJson = "{\"id\":\"x\"}"; b.replyTo = "1";
		{ ChatStore s( t.s( "chat" ) ); CHECK( s.Append( a ) && s.Append( b ) && !s.Append( a ), "a second message with the same id is ignored" ); CHECK( s.Has( "r", "1" ) && !s.Has( "r", "9" ) ); CHECK( s.Mark( "r", "1", Deliv::Sent ) && s.Mark( "r", "1", Deliv::Read ) && s.Mark( "r", "1", Deliv::Sent ) ); }
		{ ChatStore s( t.s( "chat" ) ); auto v = s.Load( "r" ); CHECK( v.size() == 2 && v[0].id == "2" && v[1].id == "1", "oldest first after a restart" ); CHECK( v[1].text == a.text && v[1].fromName == a.fromName && v[1].outgoing && v[1].deliv == Deliv::Read, "text with quotes and newlines survives; Read never goes back" );
			CHECK( v[0].manifestJson == "{\"id\":\"x\"}" && v[0].replyTo == "1" && !v[0].outgoing ); CHECK( !s.Append( a ), "duplicates are still ignored after a restart" ); CHECK( s.Load( "unknown-room" ).empty() ); }
		// a crash in the middle of a line
		{ std::string path; for ( auto &e : fs::directory_iterator( t.s( "chat/rooms" ) ) ) path = e.path().string(); { std::ofstream f( path, std::ios::app | std::ios::binary ); f << "{\"t\":\"msg\",\"id\":\"3\",\"from\":\"k\",\"te"; } ChatStore s( t.s( "chat" ) ); auto v = s.Load( "r" ); CHECK( v.size() == 2, "the torn last line is ignored, the rest is kept" );
		  CHECK( s.Append( [&] { StoredMsg c = a; c.id = "4"; c.ts = 3000; return c; }() ) && s.Load( "r" ).size() == 3, "new messages after a torn line still work" ); }
		// room ids from the network cannot escape the folder
		{ ChatStore s( t.s( "chat2" ) ); StoredMsg e = a; e.room = "../../evil"; e.id = "z"; CHECK( s.Append( e ) && s.Load( "../../evil" ).size() == 1 ); bool outside = false; for ( auto &p : fs::recursive_directory_iterator( t.d ) ) if ( p.path().string().find( "evil" ) != std::string::npos ) outside = true; CHECK( !outside, "room ids are hashed into file names" ); }
		{ ChatStore s( t.s( "chat3" ) ); CHECK( s.LoadRooms().empty() ); std::vector<StoredRoom> rs; StoredRoom r1; r1.id = "squad"; r1.title = "Squad \"Night\""; r1.group = true; r1.members = { "k1", "k2" }; StoredRoom r2; r2.id = "dm"; r2.title = "Maya"; rs = { r1, r2 }; CHECK( s.SaveRooms( rs ) ); auto back = s.LoadRooms(); CHECK( back.size() == 2 && back[0].title == r1.title && back[0].group && back[0].members.size() == 2 && !back[1].group ); }
		{ ChatStore s( t.s( "chat4" ) ); fs::create_directories( t.s( "chat4" ) ); { std::ofstream( t.s( "chat4/rooms.json" ) ) << "garbage"; } CHECK( s.LoadRooms().empty(), "a damaged rooms file is survivable" ); }
	}
	printf( "service status (who is in my session)\n" );
	{
		SessionInfo si;
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"hosting\",\"vip\":\"10.77.0.1\",\"peers\":2,\"peerList\":[{\"key\":\"k1\",\"ip\":\"10.77.0.2\",\"pingMs\":5},{\"ip\":\"10.77.0.3\"},{\"ip\":\"10.77.0.1\"},{\"ip\":\"10.77.0.2\"}],\"game\":null}", si ) && si.ok && si.state == "hosting" && si.vip == "10.77.0.1", "valid" );
		CHECK( si.peers == std::vector<std::string>( { "10.77.0.2", "10.77.0.3" } ), "our own address and duplicates are dropped: %zu", si.peers.size() );
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"joined\",\"vip\":\"10.77.0.7\",\"peerList\":[{\"ip\":\"bad\"},{\"ip\":\"10.77.0.03\"},{\"ip\":\"224.0.0.1\"},{\"ip\":\"0.0.0.0\"},{\"ip\":\"255.255.255.255\"},{\"ip\":\"1.2.3\"},{\"ip\":\"1.2.3.4.5\"},{\"ip\":\"10.77.0.1; rm -rf\"},{\"ip\":5},7,{\"ip\":\"10.77.0.9\"}]}", si ) && si.peers == std::vector<std::string>( { "10.77.0.9" } ), "only well-formed unicast addresses survive" );
		// the virtual address is reported before the adapter is up; the chat must be able to see that
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"joined\",\"vip\":\"10.77.0.7\",\"adapter\":\"opening\",\"adapterError\":\"\"}", si ) && si.vip == "10.77.0.7" && si.adapter == "opening" && si.adapterError.empty() );
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"joined\",\"vip\":\"10.77.0.7\",\"adapter\":\"error\",\"adapterError\":\"Wintun driver missing\"}", si ) && si.adapter == "error" && si.adapterError == "Wintun driver missing" );
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"hosting\",\"vip\":\"10.77.0.1\"}", si ) && si.adapter.empty(), "an older service reports no adapter state" );
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"idle\",\"vip\":\"10.77.0.1\",\"peerList\":[{\"ip\":\"10.77.0.2\"}]}", si ) && si.ok && si.vip.empty() && si.peers.empty(), "idle: no address, no peers (the chat stops listening)" );
		CHECK( ParseStatus( "{\"ok\":true,\"state\":\"hosting\",\"vip\":\"nonsense\",\"peerList\":[{\"ip\":\"10.77.0.2\"}]}", si ) && si.vip.empty() && si.peers.empty(), "a bad own address: treated as no session" );
		CHECK( !ParseStatus( "", si ) && !ParseStatus( "junk", si ) && !ParseStatus( "[]", si ) && !ParseStatus( "{\"ok\":false,\"error\":\"x\"}", si ) && !ParseStatus( "{\"state\":\"hosting\"}", si ) && !si.ok, "errors and garbage" );
		std::string big = "{\"ok\":true,\"state\":\"hosting\",\"vip\":\"10.77.0.1\",\"peerList\":["; for ( int i = 2; i < 700; i++ ) big += ( i > 2 ? "," : "" ) + std::string( "{\"ip\":\"10.77." ) + std::to_string( i / 250 ) + "." + std::to_string( i % 250 + 1 ) + "\"}"; big += "]}"; CHECK( ParseStatus( big, si ) && si.peers.size() <= 256, "a long list is capped" );
	}
	printf( "\n%d checks, %d failed\n", g_checks, g_fail ); return g_fail ? 1 : 0;
}
