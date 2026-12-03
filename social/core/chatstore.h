// Chat history on the user's own PC: one append-only text file per room (a torn last line after a crash is ignored), delivery marks as
// later lines, and a small rooms file. Nothing here talks to the network.
#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>
namespace gl::social::core {
enum class Deliv { Sending = 0, Sent = 1, Read = 2 };
struct StoredMsg { std::string id, room, from, fromName, text, replyTo, manifestJson; int64_t ts = 0; bool outgoing = false; Deliv deliv = Deliv::Sent; };
struct StoredRoom { std::string id, title; bool group = false; std::vector<std::string> members; std::string pic; int64_t picVer = 0; };   // pic: manifest JSON of the group picture (groups only); picVer orders changes   // members: public keys
class ChatStore {
public:
	explicit ChatStore( std::string dir );
	bool Append( const StoredMsg &m );                                    // false if this id is already stored (replays and duplicates are ignored)
	bool Mark( const std::string &room, const std::string &id, Deliv d ); // never goes backwards (Read stays Read)
	std::vector<StoredMsg> Load( const std::string &room );               // oldest first
	bool Has( const std::string &room, const std::string &id );
	bool SaveRooms( const std::vector<StoredRoom> &r );
	std::vector<StoredRoom> LoadRooms();
private:
	std::string Path( const std::string &room ) const; void Index( const std::string &room );
	std::string dir_; std::mutex mu_; std::map<std::string, std::set<std::string>> ids_;
};
}
