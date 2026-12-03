// The local cache of file pieces. One partial file per manifest, a persisted piece map (so a download survives a restart and can be
// paused for days), every piece verified against the manifest before it is written, and a copy-to-folder step that is separate from caching.
#pragma once
#include "manifest.h"
#include "piecemap.h"
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <vector>
namespace gl::social::core {
// ---- cache policy. What counts as "cache": data DOWNLOADED from other people (complete files and partial downloads). A file we are SENDING
// (AddSource: it lives wherever the user keeps it) is never counted and never deleted, and neither is anything in a Downloads folder.
struct CacheStats { uint64_t totalBytes = 0, completeBytes = 0, partialBytes = 0, protectedBytes = 0, limit = 0; size_t items = 0, partialItems = 0; };   // limit 0 = unlimited
struct CacheEntryInfo { std::string id; uint64_t bytes = 0; bool complete = false, isProtected = false; int64_t lastUsed = 0; };
struct CacheReport {
	uint64_t freedBytes = 0, remainingBytes = 0; size_t removed = 0, failed = 0, keptProtected = 0, keptPartial = 0; bool overLimit = false;
	std::vector<std::string> removedIds, errors; std::string note;   // note says WHY the limit could not be met (e.g. "2 partial downloads are kept so they can resume")
};
class BlobStore {
public:
	explicit BlobStore( std::string dir );
	bool Open( const Manifest &m, std::string &err );                              // starts or resumes; idempotent
	bool Known( const std::string &id ) const;
	bool GetManifest( const std::string &id, Manifest &m ) const;
	PieceMap Map( const std::string &id ) const;
	bool IsComplete( const std::string &id ) const;
	uint64_t BytesDone( const std::string &id ) const;
	bool WritePiece( const std::string &id, size_t idx, const std::string &data, std::string &err );   // verifies the hash; duplicates are fine
	bool ReadPiece( const std::string &id, size_t idx, std::string &out, std::string &err ) const;     // only pieces we have (cache, or the sender's original file)
	bool AddSource( const Manifest &m, const std::string &path, std::string &err );   // we are the sender: serve pieces from the original file
	bool SaveTo( const std::string &id, const std::string &destDir, std::string &outPath, std::string &err );   // finished files only; never overwrites
	bool FilePath( const std::string &id, std::string &path ) const;               // where a COMPLETE file lives (cache or the sender's original)
	uint64_t CacheBytes() const;
	// ---- cache management (thread-safe: the same lock as every other operation, so an eviction can never interleave with a read or a write)
	void SetClock( std::function<int64_t()> nowMs ) { std::lock_guard<std::mutex> g( mu_ ); clock_ = std::move( nowMs ); }          // tests
	void SetRemoveHook( std::function<bool( const std::string &path, std::error_code &ec )> f ) { std::lock_guard<std::mutex> g( mu_ ); rm_ = std::move( f ); }   // tests: simulate locked files / permission errors
	void SetProtectWindowMs( int64_t ms ) { std::lock_guard<std::mutex> g( mu_ ); protectMs_ = ms; }                              // anything used this recently is "in use" (default 60 s)
	void SetLimit( uint64_t bytes );                                                    // 0 = unlimited; the caller then calls EnforceLimit
	uint64_t Limit() const { std::lock_guard<std::mutex> g( mu_ ); return limit_; }
	CacheStats Stats( const std::set<std::string> &extraProtected = {} ) const;
	std::vector<CacheEntryInfo> List( const std::set<std::string> &extraProtected = {} ) const;      // least recently used first
	void Touch( const std::string &id );                                               // an attachment was opened / previewed / saved / served
	bool Pin( const std::string &id ); void Unpin( const std::string &id );            // explicit hold (e.g. a preview that is open)
	CacheReport EnforceLimit( const std::set<std::string> &extraProtected = {} );     // evicts least-recently-used COMPLETE downloads until under the limit
	CacheReport Clear( bool includePartial, const std::set<std::string> &extraProtected = {} );   // removes completed cached downloads (and, if asked, paused partial ones); protected data stays
	std::vector<std::string> TakeRemoved();                                           // ids removed since the last call (so the UI can refresh the cards)
	void FlushMeta();                                                                  // persist last-used times (also done on eviction and destruction)
	~BlobStore();                                                    // downloaded data kept in the cache (not the sender's own files)
	void Remove( const std::string &id );
private:
	struct Entry { Manifest m; PieceMap map; bool complete = false; std::string src; int64_t used = 0; };
	std::string P( const std::string &id, const char *ext ) const { return dir_ + "/" + id + ext; }
	bool Load( const std::string &id ); void SaveMap( const Entry &e ) const; Entry *Find( const std::string &id ); const Entry *Find( const std::string &id ) const;
	int64_t Now() const; bool Protected( const std::string &id, const Entry &e, int64_t now, const std::set<std::string> &x ) const; bool RemoveFiles( const std::string &id, uint64_t &freed, std::string &err ); CacheReport Evict( bool all, bool includePartial, const std::set<std::string> &x );
	std::string dir_; mutable std::mutex mu_; std::map<std::string, Entry> e_; std::function<int64_t()> clock_; std::function<bool( const std::string &, std::error_code & )> rm_; int64_t protectMs_ = 60000; uint64_t limit_ = 0; std::map<std::string, int> pins_; std::vector<std::string> removed_; bool dirty_ = false;
};
}
