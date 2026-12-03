// Tiny JSON reader (objects, arrays, strings, numbers, bool, null). No dependencies.
// Only what GameLink's own server returns needs parsing; depth and size are bounded.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gl {
struct Json {
	enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
	bool b = false; double n = 0; std::string s;
	std::vector<Json> a; std::map<std::string, Json> o;
	const Json *get( const std::string &k ) const { auto it = o.find( k ); return it == o.end() ? nullptr : &it->second; }
	std::string str( const std::string &k, const std::string &def = "" ) const { auto *v = get( k ); return v && v->type == Str ? v->s : def; }
	double num( const std::string &k, double def = 0 ) const { auto *v = get( k ); return v && v->type == Num ? v->n : def; }
};
bool ParseJson( const std::string &text, Json &out );
std::string JsonEscape( const std::string &s );
}
