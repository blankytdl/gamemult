#ifdef _WIN32
#include <gl/wintun_adapter.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include "../third_party/wintun.h"

namespace gl::vlan {
struct WintunAdapter::Fns {
	WINTUN_CREATE_ADAPTER_FUNC *Create; WINTUN_OPEN_ADAPTER_FUNC *Open; WINTUN_CLOSE_ADAPTER_FUNC *Close; WINTUN_GET_ADAPTER_LUID_FUNC *Luid;
	WINTUN_START_SESSION_FUNC *Start; WINTUN_END_SESSION_FUNC *End; WINTUN_GET_READ_WAIT_EVENT_FUNC *Event;
	WINTUN_RECEIVE_PACKET_FUNC *Recv; WINTUN_RELEASE_RECEIVE_PACKET_FUNC *Release; WINTUN_ALLOCATE_SEND_PACKET_FUNC *Alloc; WINTUN_SEND_PACKET_FUNC *Send;
};
// Fixed GUID so the adapter (and Windows' network profile for it) is stable across runs.
static const GUID kAdapterGuid = { 0x6a1c7d52, 0x3b0e, 0x4f4a, { 0x9d, 0x21, 0x47, 0x4c, 0x4c, 0x69, 0x6e, 0x6b } };

bool WintunAdapter::Open( const wchar_t *name, uint32_t ip, int prefix, int mtu, std::string &err ) {
	Close(); f_ = new Fns{};
	HMODULE m = LoadLibraryExW( L"wintun.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 );   // app dir only: no DLL hijacking via PATH/cwd
	if ( !m ) { err = "wintun.dll not found next to GameLink (reinstall)"; return false; }
	dll_ = m;
#define LOAD( member, sym ) f_->member = (decltype( f_->member ))GetProcAddress( m, sym ); if ( !f_->member ) { err = "wintun.dll is missing " sym; return false; }
	LOAD( Create, "WintunCreateAdapter" ) LOAD( Open, "WintunOpenAdapter" ) LOAD( Close, "WintunCloseAdapter" ) LOAD( Luid, "WintunGetAdapterLUID" )
	LOAD( Start, "WintunStartSession" ) LOAD( End, "WintunEndSession" ) LOAD( Event, "WintunGetReadWaitEvent" )
	LOAD( Recv, "WintunReceivePacket" ) LOAD( Release, "WintunReleaseReceivePacket" ) LOAD( Alloc, "WintunAllocateSendPacket" ) LOAD( Send, "WintunSendPacket" )
#undef LOAD
	WINTUN_ADAPTER_HANDLE a = f_->Open( name );
	if ( !a ) a = f_->Create( name, L"GameLink", &kAdapterGuid );
	if ( !a ) { err = "cannot create the virtual adapter (error " + std::to_string( GetLastError() ) + "); administrator rights are required"; return false; }
	adapter_ = a;
	NET_LUID luid; f_->Luid( a, &luid );
	// remove stale GameLink addresses, then set ours
	PMIB_UNICASTIPADDRESS_TABLE tbl = nullptr;
	if ( GetUnicastIpAddressTable( AF_INET, &tbl ) == NO_ERROR ) { for ( ULONG i = 0; i < tbl->NumEntries; i++ ) if ( tbl->Table[i].InterfaceLuid.Value == luid.Value ) DeleteUnicastIpAddressEntry( &tbl->Table[i] ); FreeMibTable( tbl ); }
	MIB_UNICASTIPADDRESS_ROW row; InitializeUnicastIpAddressEntry( &row ); row.InterfaceLuid = luid; row.Address.Ipv4.sin_family = AF_INET; row.Address.Ipv4.sin_addr.s_addr = htonl( ip );
	row.OnLinkPrefixLength = (UINT8)prefix; row.DadState = IpDadStatePreferred;
	DWORD e = CreateUnicastIpAddressEntry( &row ); if ( e != NO_ERROR && e != ERROR_OBJECT_ALREADY_EXISTS ) { err = "cannot assign the virtual IP (error " + std::to_string( e ) + ")"; return false; }
	MIB_IPINTERFACE_ROW ifr; InitializeIpInterfaceEntry( &ifr ); ifr.Family = AF_INET; ifr.InterfaceLuid = luid;
	if ( GetIpInterfaceEntry( &ifr ) == NO_ERROR ) { ifr.NlMtu = (ULONG)mtu; ifr.SitePrefixLength = 0; ifr.UseAutomaticMetric = FALSE; ifr.Metric = 5; SetIpInterfaceEntry( &ifr ); }
	session_ = f_->Start( a, 0x400000 );
	if ( !session_ ) { err = "cannot start the adapter session (error " + std::to_string( GetLastError() ) + ")"; return false; }
	readEvent_ = f_->Event( (WINTUN_SESSION_HANDLE)session_ ); return true;
}
int WintunAdapter::Read( uint8_t *buf, size_t cap, int timeoutMs ) {
	if ( !session_ ) return -1;
	for ( int tries = 0; tries < 2; tries++ ) {
		DWORD size = 0; BYTE *p = f_->Recv( (WINTUN_SESSION_HANDLE)session_, &size );
		if ( p ) { if ( size > cap ) { f_->Release( (WINTUN_SESSION_HANDLE)session_, p ); return -1; } memcpy( buf, p, size ); f_->Release( (WINTUN_SESSION_HANDLE)session_, p ); return (int)size; }
		if ( GetLastError() != ERROR_NO_MORE_ITEMS ) return -1;
		if ( tries == 0 && WaitForSingleObject( (HANDLE)readEvent_, (DWORD)timeoutMs ) != WAIT_OBJECT_0 ) return 0;
	}
	return 0;
}
bool WintunAdapter::Write( const uint8_t *p, size_t n ) {
	if ( !session_ || n == 0 || n > 0xFFFF ) return false;
	BYTE *out = f_->Alloc( (WINTUN_SESSION_HANDLE)session_, (DWORD)n ); if ( !out ) return false;   // ring full: drop (never block the network thread)
	memcpy( out, p, n ); f_->Send( (WINTUN_SESSION_HANDLE)session_, out ); return true;
}
void WintunAdapter::Close() {
	if ( session_ && f_ ) f_->End( (WINTUN_SESSION_HANDLE)session_ ); session_ = nullptr;
	if ( adapter_ && f_ ) f_->Close( (WINTUN_ADAPTER_HANDLE)adapter_ ); adapter_ = nullptr;
	if ( dll_ ) FreeLibrary( (HMODULE)dll_ ); dll_ = nullptr; delete f_; f_ = nullptr;
}
}
#endif
