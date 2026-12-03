package server

import (
	"encoding/binary"
	"net"
)

// Minimal RFC 5389 STUN Binding server (no auth, no attributes needed by clients
// other than XOR-MAPPED-ADDRESS).
const stunCookie = 0x2112A442

func stunResponse(req []byte, src *net.UDPAddr) []byte {
	if len(req) < 20 || binary.BigEndian.Uint16(req[0:2]) != 0x0001 ||
		binary.BigEndian.Uint32(req[4:8]) != stunCookie {
		return nil
	}
	if int(binary.BigEndian.Uint16(req[2:4]))+20 != len(req) {
		return nil
	}
	ip := src.IP.To4()
	fam := byte(1)
	if ip == nil {
		ip = src.IP.To16()
		fam = 2
	}
	if ip == nil {
		return nil
	}
	attrLen := 4 + len(ip)
	resp := make([]byte, 20+4+attrLen)
	binary.BigEndian.PutUint16(resp[0:], 0x0101)
	binary.BigEndian.PutUint16(resp[2:], uint16(4+attrLen))
	copy(resp[4:20], req[4:20]) // cookie + transaction id
	binary.BigEndian.PutUint16(resp[20:], 0x0020)
	binary.BigEndian.PutUint16(resp[22:], uint16(attrLen))
	resp[24] = 0
	resp[25] = fam
	binary.BigEndian.PutUint16(resp[26:], uint16(src.Port)^uint16(stunCookie>>16))
	mask := make([]byte, 16)
	binary.BigEndian.PutUint32(mask, stunCookie)
	copy(mask[4:], req[8:20])
	for i := range ip {
		resp[28+i] = ip[i] ^ mask[i]
	}
	return resp
}

func serveSTUN(pc net.PacketConn) {
	buf := make([]byte, 1500)
	for {
		n, addr, err := pc.ReadFrom(buf)
		if err != nil {
			return
		}
		ua, ok := addr.(*net.UDPAddr)
		if !ok {
			continue
		}
		if r := stunResponse(buf[:n], ua); r != nil {
			pc.WriteTo(r, addr)
		}
	}
}
