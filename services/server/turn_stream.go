package server

import (
	"encoding/binary"
	"io"
	"log"
	"net"
	"os"
	"sync"
	"time"
)

// UDP-over-TCP for networks that block UDP. GameNetworkingSockets can only talk TURN over UDP, so the client runs a
// tiny local UDP<->TLS tunnel (transport/src/tunnel.cpp) and every TURN datagram travels as one frame on a TLS
// connection to this listener:   [2-byte big-endian length][datagram]   (length 0 = keep-alive).
// The datagrams are ordinary TURN/STUN and go through exactly the same handler as UDP ones; the client is identified by
// its TCP address (zone "tcp"). Relay legs towards the other player remain UDP on this server.
const (
	maxFrame       = 4096
	maxStreamConns = 512
	maxConnsPerIP  = 8
	streamIdle     = 3 * time.Minute
)

type tcpClient struct {
	c   net.Conn
	wmu sync.Mutex
}

func (c *tcpClient) write(b []byte) {
	if len(b) == 0 || len(b) > maxFrame {
		return
	}
	if os.Getenv("GL_SVC_DEBUG") != "" {
		var typ uint16
		if len(b) >= 2 { typ = binary.BigEndian.Uint16(b[:2]) }
		head := len(b)
		if head > 24 { head = 24 }
		log.Printf("[turn-tls] tx peer=%s bytes=%d type=%04x head=%x", c.c.RemoteAddr(), len(b), typ, b[:head])
	}
	buf := make([]byte, 2+len(b))
	binary.BigEndian.PutUint16(buf, uint16(len(b)))
	copy(buf[2:], b)
	c.wmu.Lock()
	defer c.wmu.Unlock()
	c.c.SetWriteDeadline(time.Now().Add(5 * time.Second))
	if _, err := c.c.Write(buf); err != nil {
		if os.Getenv("GL_SVC_DEBUG") != "" { log.Printf("[turn-tls] tx error peer=%s: %v", c.c.RemoteAddr(), err) }
		c.c.Close() // a stuck or dead client must not hold up the relay loop
	}
}

// ServeStream accepts tunnelled clients on l (already wrapped in TLS if desired) until l is closed.
func (t *TURN) ServeStream(l net.Listener) {
	perIP := map[string]int{}
	var mu sync.Mutex
	total := 0
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		ip := ""
		if ta, ok := c.RemoteAddr().(*net.TCPAddr); ok {
			ip = ta.IP.String()
		}
		mu.Lock()
		if total >= maxStreamConns || perIP[ip] >= maxConnsPerIP {
			mu.Unlock()
			c.Close()
			continue
		}
		total++
		perIP[ip]++
		mu.Unlock()
		go func() {
			t.serveConn(c)
			mu.Lock()
			total--
			if perIP[ip]--; perIP[ip] <= 0 {
				delete(perIP, ip)
			}
			mu.Unlock()
		}()
	}
}

func (t *TURN) serveConn(c net.Conn) {
	ta, ok := c.RemoteAddr().(*net.TCPAddr)
	if !ok {
		c.Close()
		return
	}
	ua := &net.UDPAddr{IP: ta.IP, Port: ta.Port, Zone: "tcp"}
	key := ua.String()
	cl := &tcpClient{c: c}
	t.tcpMu.Lock()
	t.tcp[key] = cl
	t.tcpMu.Unlock()
	defer func() {
		c.Close()
		t.tcpMu.Lock()
		delete(t.tcp, key)
		t.tcpMu.Unlock()
		t.dropClient(key) // its allocations die with the connection
	}()
	stop := make(chan struct{})
	defer close(stop)
	go func() {
		select {
		case <-t.done:
			c.Close()
		case <-stop:
		}
	}()
	hdr := make([]byte, 2)
	buf := make([]byte, maxFrame)
	c.SetReadDeadline(time.Now().Add(15 * time.Second)) // TLS handshake + first frame
	for {
		if _, err := io.ReadFull(c, hdr); err != nil {
			return
		}
		n := int(binary.BigEndian.Uint16(hdr))
		if n > maxFrame {
			return // protocol violation: hang up
		}
		if n > 0 {
			if _, err := io.ReadFull(c, buf[:n]); err != nil {
				return
			}
			if os.Getenv("GL_SVC_DEBUG") != "" {
				var typ uint16
				if n >= 2 { typ = binary.BigEndian.Uint16(buf[:2]) }
				log.Printf("[turn-tls] rx peer=%s bytes=%d type=%04x head=%x", key, n, typ, buf[:min(n, 24)])
			}
			t.tcpIn.Add(1)
			t.dispatch(ua, append([]byte(nil), buf[:n]...))
		}
		c.SetReadDeadline(time.Now().Add(streamIdle))
	}
}

func (t *TURN) dropClient(key string) {
	t.mu.Lock()
	defer t.mu.Unlock()
	for k, a := range t.allocs {
		if a.client.String() == key {
			a.relay.Close()
			delete(t.allocs, k)
		}
	}
}
