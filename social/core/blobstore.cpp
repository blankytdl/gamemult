#include "blobstore.h"
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <gl/identity.h>
#include <gl/json.h>
namespace fs = std::filesystem;
namespace gl::social::core {
static bool SafeId( const std::string &id ) { if ( id.size() != 64 ) return false; for ( char c : id ) if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) return false; return true; }
static bool WriteText( const std::string &path, const std::string &s ) { std::string tmp = path + ".tmp"; { std::ofstream f( tmp, std::ios::binary | std::ios::trunc ); if ( !f ) return false; f << s; if ( !f ) return false; } std::error_code ec; fs::rename( tmp, path, ec ); return !ec; }
static bool ReadText( const std::string &path, std::string &s ) { std::ifstream f( path, std::ios::binary ); if ( !f ) return false; s.assign( std::istreambuf_iterator<char>( f ), {} ); return true; }
BlobStore::BlobStore( std::string dir ) : dir_( std::move( dir ) ) { std::error_code ec; fs::create_directories( dir_, ec ); }
BlobStore::Entry *BlobStore::Find( const std::string &id ) { auto it = e_.find( id ); return it == e_.end() ? nullptr : &it->second; }
const BlobStore::Entry *BlobStore::Find( const std::string &id ) const { auto it = e_.find( id ); return it == e_.end() ? nullptr : &it->second; }
void BlobStore::SaveMap( const Entry &e ) const { WriteText( P( e.m.id, ".map" ), e.map.ToHex() ); }
bool BlobStore::Load( const std::string &id ) {   // a manifest saved by an earlier run
	std::string txt; if ( !SafeId( id ) || !ReadText( P( id, ".json" ), txt ) ) return false; Json j; Manifest m; std::string err; if ( !ParseJson( txt, j ) || !ManifestFromJson( j, m, err ) || m.id != id ) return false;
	Entry e; e.m = m; e.map = PieceMap( m.PieceCount() ); std::error_code ec;
	if ( fs::exists( P( id, ".blob" ), ec ) && fs::file_size( P( id, ".blob" ), ec ) == m.size ) { e.complete = true; e.map.SetAll(); }
	else { std::string mapHex; PieceMap pm; if ( ReadText( P( id, ".map" ), mapHex ) && PieceMap::FromHex( mapHex, m.PieceCount(), pm ) && fs::exists( P( id, ".part" ), ec ) ) e.map = pm; if ( e.map.Complete() && m.PieceCount() ) e.map = PieceMap( m.PieceCount() ); }   // a map without its data is not trusted
	std::string src; if ( ReadText( P( id, ".src" ), src ) ) { e.src = src; e.map.SetAll(); e.complete = true; }
	{ std::string meta; if ( ReadText( P( id, ".meta" ), meta ) ) { try { e.used = std::stoll( meta ); } catch ( ... ) { e.used = 0; } } if ( e.used < 0 ) e.used = 0;
	  if ( !e.used && e.src.empty() ) { auto t = fs::last_write_time( P( id, e.complete ? ".blob" : ".part" ), ec ); if ( !ec ) e.used = std::chrono::duration_cast<std::chrono::milliseconds>( t.time_since_epoch() ).count() - 0; } }   // no record (older cache): fall back to the file's own time
	e_[id] = e; return true;
}
bool BlobStore::Open( const Manifest &m, std::string &err ) {
	std::lock_guard<std::mutex> g( mu_ ); if ( !SafeId( m.id ) || ComputeManifestId( m ) != m.id ) { err = "bad manifest"; return false; } if ( Find( m.id ) ) return true; if ( Load( m.id ) ) return true;
	if ( !WriteText( P( m.id, ".json" ), ManifestToJson( m ) ) ) { err = "cannot write the cache"; return false; }
	Entry e; e.m = m; e.map = PieceMap( m.PieceCount() );
	if ( m.size == 0 ) { std::ofstream( P( m.id, ".blob" ), std::ios::binary ); e.complete = true; }
	else { std::error_code ec; { std::ofstream( P( m.id, ".part" ), std::ios::binary ); } fs::resize_file( P( m.id, ".part" ), m.size, ec ); if ( ec ) { err = "no room in the cache"; return false; } }
	SaveMap( e ); e_[m.id] = e; return true;
}
bool BlobStore::Known( const std::string &id ) const { std::lock_guard<std::mutex> g( mu_ ); return Find( id ) != nullptr; }
bool BlobStore::GetManifest( const std::string &id, Manifest &m ) const { std::lock_guard<std::mutex> g( mu_ ); auto *e = Find( id ); if ( !e ) return false; m = e->m; return true; }
PieceMap BlobStore::Map( const std::string &id ) const { std::lock_guard<std::mutex> g( mu_ ); auto *e = Find( id ); return e ? e->map : PieceMap(); }
bool BlobStore::IsComplete( const std::string &id ) const { std::lock_guard<std::mutex> g( mu_ ); auto *e = Find( id ); return e && e->complete; }
uint64_t BlobStore::BytesDone( const std::string &id ) const { std::lock_guard<std::mutex> g( mu_ ); auto *e = Find( id ); if ( !e ) return 0; uint64_t n = 0; for ( size_t i = 0; i < e->m.PieceCount(); i++ ) if ( e->map.Has( i ) ) n += e->m.PieceLen( i ); return n; }
bool BlobStore::WritePiece( const std::string &id, size_t idx, const std::string &data, std::string &err ) {
	std::lock_guard<std::mutex> g( mu_ ); Entry *e = Find( id ); if ( !e ) { err = "unknown file"; return false; } if ( idx >= e->m.PieceCount() ) { err = "no such piece"; return false; }
	if ( e->map.Has( idx ) ) return true; if ( data.size() != e->m.PieceLen( idx ) ) { err = "wrong piece length"; return false; } if ( Sha256Hex( data ) != e->m.pieces[idx] ) { err = "piece does not match its hash"; return false; }
	{ std::fstream f( P( id, ".part" ), std::ios::in | std::ios::out | std::ios::binary ); if ( !f ) { err = "cannot write the cache"; return false; } f.seekp( std::streamoff( uint64_t( idx ) * e->m.pieceSize ) ); f.write( data.data(), std::streamsize( data.size() ) ); f.flush(); if ( !f ) { err = "disk full?"; return false; } }
	e->map.Set( idx ); SaveMap( *e );
	if ( e->map.Complete() ) { std::error_code ec; fs::rename( P( id, ".part" ), P( id, ".blob" ), ec ); if ( ec ) { err = "cannot finish the file"; return false; } e->complete = true; e->used = Now(); dirty_ = true; }
	return true;
}
bool BlobStore::ReadPiece( const std::string &id, size_t idx, std::string &out, std::string &err ) const {
	std::lock_guard<std::mutex> g( mu_ ); const Entry *e = Find( id ); if ( !e ) { err = "unknown file"; return false; } if ( idx >= e->m.PieceCount() || !e->map.Has( idx ) ) { err = "piece not available"; return false; }
	std::string path = !e->src.empty() ? e->src : e->complete ? P( id, ".blob" ) : P( id, ".part" ); std::ifstream f( path, std::ios::binary ); if ( !f ) { err = "cannot read"; return false; }
	const_cast<Entry *>( e )->used = Now(); const_cast<BlobStore *>( this )->dirty_ = true;   // serving a piece is use
	size_t n = e->m.PieceLen( idx ); out.assign( n, '\0' ); f.seekg( std::streamoff( uint64_t( idx ) * e->m.pieceSize ) ); f.read( &out[0], std::streamsize( n ) ); if ( size_t( f.gcount() ) != n ) { err = "short read"; return false; }
	if ( Sha256Hex( out ) != e->m.pieces[idx] ) { err = "the file changed on disk"; return false; } return true;   // never serve data that does not match the manifest
}
bool BlobStore::AddSource( const Manifest &m, const std::string &path, std::string &err ) {
	std::lock_guard<std::mutex> g( mu_ ); if ( !SafeId( m.id ) || ComputeManifestId( m ) != m.id ) { err = "bad manifest"; return false; } std::error_code ec; if ( !fs::exists( path, ec ) ) { err = "file not found"; return false; }
	if ( !WriteText( P( m.id, ".json" ), ManifestToJson( m ) ) || !WriteText( P( m.id, ".src" ), path ) ) { err = "cannot write the cache"; return false; }
	Entry e; e.m = m; e.map = PieceMap( m.PieceCount() ); e.map.SetAll(); e.complete = true; e.src = path; e_[m.id] = e; return true;
}
bool BlobStore::SaveTo( const std::string &id, const std::string &destDir, std::string &outPath, std::string &err ) {
	std::lock_guard<std::mutex> g( mu_ ); Entry *e = Find( id ); if ( !e || !e->complete ) { err = "the file is not complete yet"; return false; }
	e->used = Now(); dirty_ = true; std::error_code ec; fs::create_directories( destDir, ec ); if ( ec ) { err = "cannot create the download folder"; return false; }
	std::string name = SafeFileName( e->m.name ); fs::path dst = fs::path( destDir ) / name; std::string stem = dst.stem().string(), ext = dst.extension().string();
	for ( int i = 1; fs::exists( dst, ec ); i++ ) { if ( i > 9999 ) { err = "too many files with this name"; return false; } dst = fs::path( destDir ) / ( stem + " (" + std::to_string( i ) + ")" + ext ); }
	fs::copy_file( !e->src.empty() ? fs::path( e->src ) : fs::path( P( id, ".blob" ) ), dst, fs::copy_options::none, ec ); if ( ec ) { err = "copy failed: " + ec.message(); return false; } outPath = dst.string(); return true;
}
bool BlobStore::FilePath( const std::string &id, std::string &path ) const { std::lock_guard<std::mutex> g( mu_ ); const Entry *e = Find( id ); if ( !e || !e->complete ) return false; const_cast<Entry *>( e )->used = Now(); const_cast<BlobStore *>( this )->dirty_ = true; path = !e->src.empty() ? e->src : P( id, ".blob" ); return true; }
uint64_t BlobStore::CacheBytes() const { std::lock_guard<std::mutex> g( mu_ ); uint64_t n = 0; for ( auto &kv : e_ ) if ( kv.second.src.empty() ) { for ( size_t i = 0; i < kv.second.m.PieceCount(); i++ ) if ( kv.second.map.Has( i ) ) n += kv.second.m.PieceLen( i ); } return n; }
void BlobStore::Remove( const std::string &id ) { std::lock_guard<std::mutex> g( mu_ ); if ( !SafeId( id ) ) return; e_.erase( id ); std::error_code ec; for ( const char *x : { ".json", ".map", ".part", ".blob", ".src", ".meta" } ) fs::remove( P( id, x ), ec );  }
// ======== cache management
int64_t BlobStore::Now() const { return clock_ ? clock_() : std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::system_clock::now().time_since_epoch() ).count(); }
BlobStore::~BlobStore() { FlushMeta(); }
void BlobStore::FlushMeta() { std::lock_guard<std::mutex> g( mu_ ); if ( !dirty_ ) return; for ( auto &kv : e_ ) if ( kv.second.src.empty() && kv.second.used ) WriteText( P( kv.first, ".meta" ), std::to_string( kv.second.used ) ); dirty_ = false; }
void BlobStore::SetLimit( uint64_t bytes ) { std::lock_guard<std::mutex> g( mu_ ); limit_ = bytes; }
void BlobStore::Touch( const std::string &id ) { std::lock_guard<std::mutex> g( mu_ ); if ( Entry *e = Find( id ) ) { e->used = Now(); dirty_ = true; } }
bool BlobStore::Pin( const std::string &id ) { std::lock_guard<std::mutex> g( mu_ ); if ( !Find( id ) ) return false; ++pins_[id]; return true; }
void BlobStore::Unpin( const std::string &id ) { std::lock_guard<std::mutex> g( mu_ ); auto it = pins_.find( id ); if ( it != pins_.end() && --it->second <= 0 ) pins_.erase( it ); if ( Entry *e = Find( id ) ) { e->used = Now(); dirty_ = true; } }
bool BlobStore::Protected( const std::string &id, const Entry &e, int64_t now, const std::set<std::string> &x ) const {
	if ( x.count( id ) || pins_.count( id ) ) return true; return e.used && now - e.used < protectMs_;   // active download/upload (caller), explicit hold, or used within the last minute
}
static uint64_t HeldBytes( const Manifest &m, const PieceMap &map, bool complete ) { if ( complete ) return m.size; uint64_t n = 0; for ( size_t i = 0; i < m.PieceCount(); i++ ) if ( map.Has( i ) ) n += m.PieceLen( i ); return n; }
CacheStats BlobStore::Stats( const std::set<std::string> &x ) const {
	std::lock_guard<std::mutex> g( mu_ ); CacheStats s; s.limit = limit_; int64_t now = Now();
	for ( auto &kv : e_ ) { const Entry &e = kv.second; if ( !e.src.empty() ) continue; uint64_t b = HeldBytes( e.m, e.map, e.complete ); if ( e.complete ) s.completeBytes += b; else { s.partialBytes += b; if ( b ) ++s.partialItems; } s.totalBytes += b; ++s.items; if ( Protected( kv.first, e, now, x ) ) s.protectedBytes += b; }
	return s;
}
std::vector<CacheEntryInfo> BlobStore::List( const std::set<std::string> &x ) const {
	std::lock_guard<std::mutex> g( mu_ ); std::vector<CacheEntryInfo> v; int64_t now = Now();
	for ( auto &kv : e_ ) { const Entry &e = kv.second; if ( !e.src.empty() ) continue; CacheEntryInfo i; i.id = kv.first; i.bytes = HeldBytes( e.m, e.map, e.complete ); i.complete = e.complete; i.lastUsed = e.used; i.isProtected = Protected( kv.first, e, now, x ); v.push_back( i ); }
	std::sort( v.begin(), v.end(), []( const CacheEntryInfo &a, const CacheEntryInfo &b ) { return a.lastUsed != b.lastUsed ? a.lastUsed < b.lastUsed : a.id < b.id; } ); return v;   // deterministic: oldest first, ties by id
}
bool BlobStore::RemoveFiles( const std::string &id, uint64_t &freed, std::string &err ) {
	auto rm = [&]( const char *ext, std::error_code &ec ) { std::string p = P( id, ext ); std::error_code e0; if ( !fs::exists( p, e0 ) ) { ec.clear(); return true; } if ( rm_ ) return rm_( p, ec ); fs::remove( p, ec ); return !ec; };
	std::error_code ec; Entry *e = Find( id ); uint64_t held = e ? HeldBytes( e->m, e->map, e->complete ) : 0;
	for ( const char *ext : { ".blob", ".part" } ) if ( !rm( ext, ec ) ) { err = "could not delete the cached file (" + ec.message() + ")"; return false; }   // the data goes first; if it is locked nothing is touched and the entry stays
	for ( const char *ext : { ".map", ".meta", ".json" } ) { std::error_code e2; rm( ext, e2 ); }                                          // small bookkeeping files: failing here does not leave data behind
	freed += held; e_.erase( id ); pins_.erase( id ); removed_.push_back( id ); return true;
}
CacheReport BlobStore::Evict( bool all, bool includePartial, const std::set<std::string> &x ) {
	CacheReport r; int64_t now = Now(); std::vector<CacheEntryInfo> order;
	for ( auto &kv : e_ ) { const Entry &e = kv.second; if ( !e.src.empty() ) continue; CacheEntryInfo i; i.id = kv.first; i.bytes = HeldBytes( e.m, e.map, e.complete ); i.complete = e.complete; i.lastUsed = e.used; i.isProtected = Protected( kv.first, e, now, x ); order.push_back( i ); }
	std::sort( order.begin(), order.end(), []( const CacheEntryInfo &a, const CacheEntryInfo &b ) { return a.lastUsed != b.lastUsed ? a.lastUsed < b.lastUsed : a.id < b.id; } );
	uint64_t total = 0; for ( auto &i : order ) total += i.bytes;
	for ( auto &i : order ) {
		if ( !all && ( !limit_ || total <= limit_ ) ) break;
		if ( i.isProtected ) { ++r.keptProtected; continue; }
		if ( !i.complete && !( all && includePartial ) ) { ++r.keptPartial; continue; }   // partial downloads are only ever dropped by an explicit Clear that asks for it
		std::string err; uint64_t freed = 0; if ( RemoveFiles( i.id, freed, err ) ) { total -= i.bytes; r.freedBytes += freed; ++r.removed; r.removedIds.push_back( i.id ); } else { ++r.failed; r.errors.push_back( err ); }
	}
	r.remainingBytes = total; r.overLimit = !all && limit_ && total > limit_;
	if ( r.overLimit ) { std::string why; if ( r.keptProtected ) why += std::to_string( r.keptProtected ) + " item(s) are in use or recently used"; if ( r.keptPartial ) why += ( why.empty() ? "" : ", " ) + std::to_string( r.keptPartial ) + " partial download(s) are kept so they can resume"; if ( r.failed ) why += ( why.empty() ? "" : ", " ) + std::to_string( r.failed ) + " file(s) could not be deleted"; r.note = "The cache is over its limit for now: " + why + "."; }
	else if ( all && ( r.failed || ( r.keptProtected || r.keptPartial ) ) ) { std::string why; if ( r.keptProtected ) why += std::to_string( r.keptProtected ) + " item(s) in use were kept"; if ( r.keptPartial ) why += ( why.empty() ? "" : ", " ) + std::to_string( r.keptPartial ) + " partial download(s) were kept"; if ( r.failed ) why += ( why.empty() ? "" : ", " ) + std::to_string( r.failed ) + " could not be deleted"; r.note = why + "."; }
	dirty_ = true; return r;
}
CacheReport BlobStore::EnforceLimit( const std::set<std::string> &x ) { CacheReport r; { std::lock_guard<std::mutex> g( mu_ ); r = Evict( false, false, x ); } FlushMeta(); return r; }
CacheReport BlobStore::Clear( bool includePartial, const std::set<std::string> &x ) { CacheReport r; { std::lock_guard<std::mutex> g( mu_ ); r = Evict( true, includePartial, x ); } FlushMeta(); return r; }
std::vector<std::string> BlobStore::TakeRemoved() { std::lock_guard<std::mutex> g( mu_ ); std::vector<std::string> v; v.swap( removed_ ); return v; }
}
