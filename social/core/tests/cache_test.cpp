// Cache policy: usage accounting, LRU order, restart persistence, limit enforcement, clear, protection, failures. Deterministic clock; no sleeps.
#include "../blobstore.h"
#include "../manifest.h"
#include <cstdio>
#include <filesystem>
#include <unistd.h>
#include <gl/json.h>
#include <fstream>
namespace fs = std::filesystem;
using namespace gl::social::core;
static int g_pass = 0, g_fail = 0;
#define CHECK(x, ...) do { if( x ) ++g_pass; else { ++g_fail; std::printf( "FAIL %s:%d  %s\n", __FILE__, __LINE__, #x ); } } while( 0 )
static std::string Tmp() { static int n = 0; fs::path p = fs::temp_directory_path() / ( "glcache" + std::to_string( getpid() ) + "_" + std::to_string( n++ ) ); fs::remove_all( p ); fs::create_directories( p ); return p.string(); }
static std::string Make( const std::string &dir, const std::string &name, size_t n, unsigned seed ) { std::string path = dir + "/" + name; std::ofstream f( path, std::ios::binary ); unsigned x = seed; for( size_t i = 0; i < n; i++ ) { x = x * 1664525u + 1013904223u; f.put( char( x >> 24 ) ); } return path; }
// put a file into the store as a DOWNLOADED cache entry (what a transfer would produce)
static std::string Download( BlobStore &b, const std::string &srcDir, const std::string &name, size_t n, unsigned seed, bool complete = true ) {
	std::string p = Make( srcDir, name, n, seed ); Manifest m; std::string err; if( !BuildManifest( p, name, m, err ) ) return ""; if( !b.Open( m, err ) ) return "";
	size_t pieces = m.PieceCount(); std::ifstream f( p, std::ios::binary ); for( size_t i = 0; i < pieces; i++ ) { if( !complete && i + 1 == pieces ) break; std::string d( m.PieceLen( i ), '\0' ); f.read( &d[0], d.size() ); if( !b.WritePiece( m.id, i, d, err ) ) return ""; }
	return m.id;
}
int main() {
	int64_t clk = 1000000; const size_t MB = 1024 * 1024; std::string src = Tmp();
	{   // accounting, LRU order, limit enforcement
		BlobStore b( Tmp() ); b.SetClock( [&] { return clk; } ); b.SetProtectWindowMs( 1000 );
		std::string a = Download( b, src, "a.bin", 300 * 1024, 1 ); clk += 10000; std::string c = Download( b, src, "b.bin", 300 * 1024, 2 ); clk += 10000; std::string d = Download( b, src, "c.bin", 300 * 1024, 3 ); clk += 10000;
		CHECK( !a.empty() && !c.empty() && !d.empty() ); CacheStats s = b.Stats(); CHECK( s.completeBytes == 900 * 1024 && s.partialBytes == 0 && s.totalBytes == 900 * 1024 && s.items == 3 );
		auto l = b.List(); CHECK( l.size() == 3 && l[0].id == a && l[1].id == c && l[2].id == d, "oldest first" );
		std::string srcOnly = Make( src, "mine.bin", 500 * 1024, 9 ); Manifest ms; std::string err; BuildManifest( srcOnly, "mine.bin", ms, err ); CHECK( b.AddSource( ms, srcOnly, err ) ); CHECK( b.Stats().totalBytes == 900 * 1024, "the sender's own file is not cache" );
		std::string path; b.FilePath( a, path ); clk += 5000; CHECK( b.List()[0].id == c, "opening a file makes it recently used" );   // a is now newest, b oldest
		b.SetLimit( 700 * 1024 ); CacheReport r = b.EnforceLimit(); CHECK( r.removed == 1 && r.removedIds[0] == c && r.freedBytes == 300 * 1024 && r.remainingBytes == 600 * 1024 && !r.overLimit, "evicts the least recently used completed download" );
		CHECK( !b.Known( c ) && b.Known( a ) && b.Known( d ) ); CHECK( b.TakeRemoved() == std::vector<std::string>{ c } && b.TakeRemoved().empty() );
		b.SetLimit( 0 ); CHECK( b.EnforceLimit().removed == 0, "unlimited evicts nothing" ); CHECK( fs::exists( srcOnly ), "the user's original file survives" ); CHECK( b.IsComplete( ms.id ) );
	}
	{   // restart persistence of last-used order
		std::string dir = Tmp(); std::string x, y;
		{ BlobStore b( dir ); b.SetClock( [&] { return clk; } ); x = Download( b, src, "x.bin", 200 * 1024, 11 ); clk += 1000; y = Download( b, src, "y.bin", 200 * 1024, 12 ); clk += 1000; std::string p; b.FilePath( x, p ); clk += 1000; }   // x used last
		BlobStore b2( dir ); std::string err; Manifest m; { std::ifstream f( dir + "/" + x + ".json" ); CHECK( f.good() ); }
		for( auto &id : { x, y } ) { /* entries are loaded lazily on Open: re-open them as a restart would */ std::ifstream f( dir + "/" + id + ".json" ); std::string t( ( std::istreambuf_iterator<char>( f ) ), {} ); gl::Json j; gl::ParseJson( t, j ); Manifest mm; ManifestFromJson( j, mm, err ); b2.Open( mm, err ); }
		auto l = b2.List(); CHECK( l.size() == 2 && l[0].id == y && l[1].id == x, "the order survived a restart" ); CHECK( b2.IsComplete( x ) && b2.IsComplete( y ) );
	}
	{   // clear: completed removed, partial kept (resumable), protected kept
		BlobStore b( Tmp() ); b.SetClock( [&] { return clk; } ); b.SetProtectWindowMs( 1000 ); std::string done = Download( b, src, "d.bin", 250 * 1024, 21 ); std::string part = Download( b, src, "p.bin", 600 * 1024, 22, false ); std::string act = Download( b, src, "act.bin", 250 * 1024, 23 ); clk += 100000;
		CacheStats s = b.Stats(); CHECK( s.partialItems == 1 && s.partialBytes > 0 && s.partialBytes < 600 * 1024 );
		uint64_t partBytes = b.BytesDone( part ); CacheReport r = b.Clear( false, { act } ); CHECK( r.removed == 1 && r.removedIds[0] == done && r.keptProtected == 1 && r.keptPartial == 1 && !r.note.empty(), "completed removed; active and partial kept, and we say so" );
		CHECK( b.BytesDone( part ) == partBytes && b.Known( part ), "the partial download can still resume" ); CHECK( b.IsComplete( act ) );
		CacheReport r2 = b.Clear( true, { act } ); CHECK( r2.removed == 1 && r2.removedIds[0] == part, "an explicit clear may drop partials" ); CHECK( b.IsComplete( act ), "but never an active transfer" );
		clk += 100000; CacheReport r3 = b.Clear( false ); CHECK( r3.removed == 1 && b.Stats().totalBytes == 0 && r3.note.empty() );
	}
	{   // recently used and pinned data is protected; if that stops us meeting the limit we say why
		BlobStore b( Tmp() ); b.SetClock( [&] { return clk; } ); b.SetProtectWindowMs( 60000 ); std::string a = Download( b, src, "r1.bin", 300 * 1024, 31 ); clk += 1000; std::string c = Download( b, src, "r2.bin", 300 * 1024, 32 );
		b.SetLimit( 100 * 1024 ); CacheReport r = b.EnforceLimit(); CHECK( r.removed == 0 && r.overLimit && r.keptProtected == 2 && !r.note.empty(), "just-completed files are in use: the limit is exceeded temporarily and reported" );
		clk += 120000; b.Pin( a ); r = b.EnforceLimit(); CHECK( r.removed == 1 && r.removedIds[0] == c && r.overLimit && b.Known( a ), "a pinned (open) file is kept" ); b.Unpin( a ); clk += 120000; r = b.EnforceLimit(); CHECK( r.removed == 1 && !b.Known( a ) );
	}
	{   // failures are real: a locked/permission-denied file is neither deleted nor counted as freed
		BlobStore b( Tmp() ); b.SetClock( [&] { return clk; } ); b.SetProtectWindowMs( 1000 ); std::string a = Download( b, src, "l1.bin", 200 * 1024, 41 ); clk += 5000; std::string c = Download( b, src, "l2.bin", 200 * 1024, 42 ); clk += 5000;
		b.SetRemoveHook( [&]( const std::string &p, std::error_code &ec ) { if( p.find( a ) != std::string::npos && p.find( ".blob" ) != std::string::npos ) { ec = std::make_error_code( std::errc::permission_denied ); return false; } fs::remove( p, ec ); return !ec; } );
		CacheReport r = b.Clear( false ); CHECK( r.failed == 1 && r.removed == 1 && r.removedIds[0] == c && r.freedBytes == 200 * 1024 && !r.errors.empty() && !r.note.empty(), "partial failure is reported, success is not claimed" ); CHECK( b.Known( a ) && b.IsComplete( a ) && b.Stats().completeBytes == 200 * 1024, "the locked file is still there and still counted" );
		b.SetRemoveHook( nullptr ); r = b.Clear( false ); CHECK( r.removed == 1 && r.failed == 0 && b.Stats().totalBytes == 0, "retry works once it is unlocked" );
	}
	{   // eviction vs a concurrent read: the same lock, so a read either gets verified data or a clean failure
		BlobStore b( Tmp() ); b.SetClock( [&] { return clk; } ); b.SetProtectWindowMs( 0 ); std::string a = Download( b, src, "t.bin", 400 * 1024, 51 ); clk += 10; std::string out, err; CHECK( b.ReadPiece( a, 0, out, err ) ); b.Clear( false ); CHECK( !b.ReadPiece( a, 0, out, err ) && !err.empty(), "after eviction a read fails cleanly" );
	}
	std::printf( "cache_test: %d passed, %d failed\n", g_pass, g_fail ); return g_fail ? 1 : 0;
}
