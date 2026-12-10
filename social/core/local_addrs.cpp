#include "local_addrs.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif
namespace gl::social::core {
std::vector<LocalIpv4> ListLocalIpv4() {
	std::vector<LocalIpv4> out;
#ifdef _WIN32
	ULONG len = 16 * 1024; std::vector<unsigned char> buf; ULONG rc = ERROR_BUFFER_OVERFLOW;
	for ( int i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; i++ ) { buf.assign( len, 0 ); rc = GetAdaptersAddresses( AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (IP_ADAPTER_ADDRESSES *)buf.data(), &len ); }
	if ( rc != NO_ERROR ) return out;
	for ( IP_ADAPTER_ADDRESSES *a = (IP_ADAPTER_ADDRESSES *)buf.data(); a; a = a->Next ) {
		std::string name; for ( const wchar_t *w = a->FriendlyName; w && *w; ++w ) name += *w < 128 ? char( *w ) : '?';   // display only
		for ( IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next ) {
			if ( !u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET ) continue;
			char ip[INET_ADDRSTRLEN] = {}; inet_ntop( AF_INET, &( (sockaddr_in *)u->Address.lpSockaddr )->sin_addr, ip, sizeof( ip ) );
			LocalIpv4 l; l.name = name; l.ip = ip; l.up = a->OperStatus == IfOperStatusUp; l.usable = l.up && u->DadState == IpDadStatePreferred; out.push_back( l );   // a "tentative" address (DAD running) fails to bind with WSAEADDRNOTAVAIL
		}
	}
#else
	ifaddrs *list = nullptr; if ( getifaddrs( &list ) != 0 ) return out;
	for ( ifaddrs *a = list; a; a = a->ifa_next ) {
		if ( !a->ifa_addr || a->ifa_addr->sa_family != AF_INET ) continue;
		char ip[INET_ADDRSTRLEN] = {}; inet_ntop( AF_INET, &( (sockaddr_in *)a->ifa_addr )->sin_addr, ip, sizeof( ip ) );
		LocalIpv4 l; l.name = a->ifa_name ? a->ifa_name : ""; l.ip = ip; l.up = ( a->ifa_flags & IFF_UP ) != 0; l.usable = l.up; out.push_back( l );
	}
	freeifaddrs( list );
#endif
	return out;
}
bool HasUsableLocalIpv4( const std::string &ip ) {
#ifndef _WIN32
	// POSIX defines the whole 127.0.0.0/8 block as loopback. getifaddrs commonly
	// reports only 127.0.0.1, although other 127/8 addresses can be bound directly.
	in_addr a{};
	if ( inet_pton( AF_INET, ip.c_str(), &a ) == 1 && ( ntohl( a.s_addr ) >> 24 ) == 127 ) return true;
#endif
	for ( auto &l : ListLocalIpv4() ) if ( l.ip == ip && l.usable ) return true;
	return false;
}
}
