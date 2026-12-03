// Windows virtual network adapter (Wintun, layer 3). Needs Administrator/LocalSystem and wintun.dll next
// to the executable (loaded from the application directory only, never via PATH). Windows-only.
#pragma once
#ifdef _WIN32
#include <cstdint>
#include <string>

namespace gl::vlan {
class WintunAdapter {
public:
	~WintunAdapter() { Close(); }
	bool Open( const wchar_t *name, uint32_t ip, int prefix, int mtu, std::string &err );
	int Read( uint8_t *buf, size_t cap, int timeoutMs );   // >0 bytes, 0 timeout, -1 error/closed
	bool Write( const uint8_t *p, size_t n );
	void Close();
private:
	void *dll_ = nullptr, *adapter_ = nullptr, *session_ = nullptr, *readEvent_ = nullptr; struct Fns; Fns *f_ = nullptr;
};
}
#endif
