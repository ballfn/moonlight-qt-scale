package main

/*
#include <stdlib.h>
*/
import "C"

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
	"unsafe"

	"tailscale.com/ipn"
	"tailscale.com/tsnet"
)

type PeerInfo struct {
	Name    string `json:"name"`
	DNSName string `json:"dnsName"`
	IP      string `json:"ip"`
	OS      string `json:"os"`
	Online  bool   `json:"online"`
}

type StatusResponse struct {
	State    string     `json:"state"`
	AuthURL  string     `json:"authUrl"`
	SelfIP   string     `json:"selfIp"`
	SelfName string     `json:"selfName"`
	Error    string     `json:"error"`
	Peers    []PeerInfo `json:"peers"`
}

type udpFlow struct {
	tsConn   net.Conn
	lastSeen time.Time
}

type hostTunnel struct {
	targetHost string
	basePort   int
	localIP    string
	cancel     context.CancelFunc
	listeners  []io.Closer
}

var (
	mu          sync.Mutex
	stateDir    string
	hostname    = "moonlight-portable"
	server      *tsnet.Server
	startCancel context.CancelFunc
	lastError   string
	authURL     string
	tunnels     = make(map[string]*hostTunnel)
	nextSlot    = 2 // 127.0.0.2 .. 127.0.0.250
)

//export ts_init
func ts_init(cStateDir *C.char, cHostname *C.char) C.int {
	mu.Lock()
	defer mu.Unlock()

	if cStateDir != nil {
		raw := strings.TrimSpace(C.GoString(cStateDir))
		if raw != "" {
			stateDir = filepath.Clean(raw)
		}
	}
	if stateDir == "" {
		if exePath, err := os.Executable(); err == nil {
			stateDir = filepath.Join(filepath.Dir(exePath), "tailscale")
		} else {
			stateDir = filepath.Join(".", "tailscale")
		}
	}
	if cHostname != nil {
		h := strings.TrimSpace(C.GoString(cHostname))
		if h != "" {
			hostname = h
		}
	}
	if err := os.MkdirAll(stateDir, 0o700); err != nil {
		lastError = fmt.Sprintf("creating state directory %q: %v", stateDir, err)
		return -1
	}
	_ = os.Setenv("TS_LOGS_DIR", filepath.Join(stateDir, "logs"))
	lastError = ""
	return 0
}

//export ts_start
func ts_start(cAuthKey *C.char) C.int {
	mu.Lock()
	if server != nil {
		mu.Unlock()
		return 0
	}
	authKey := ""
	if cAuthKey != nil {
		authKey = strings.TrimSpace(C.GoString(cAuthKey))
	}
	lastError = ""
	authURL = ""

	srv := &tsnet.Server{
		Dir:      stateDir,
		Hostname: hostname,
		AuthKey:  authKey,
		Logf:     func(string, ...any) {},
	}
	ctx, cancel := context.WithCancel(context.Background())
	server = srv
	startCancel = cancel
	mu.Unlock()

	go func() {
		if err := srv.Start(); err != nil {
			mu.Lock()
			lastError = err.Error()
			mu.Unlock()
			return
		}
		lc, err := srv.LocalClient()
		if err != nil {
			mu.Lock()
			lastError = err.Error()
			mu.Unlock()
			return
		}
		watcher, err := lc.WatchIPNBus(ctx, ipn.NotifyInitialState|ipn.NotifyNoPrivateKeys)
		if err != nil {
			return
		}
		defer watcher.Close()
		for {
			n, err := watcher.Next()
			if err != nil {
				return
			}
			if n.BrowseToURL != nil {
				mu.Lock()
				authURL = *n.BrowseToURL
				mu.Unlock()
			}
		}
	}()

	return 0
}

func stopLocked() {
	for k, tun := range tunnels {
		tun.close()
		delete(tunnels, k)
	}
	if startCancel != nil {
		startCancel()
		startCancel = nil
	}
	if server != nil {
		_ = server.Close()
		server = nil
	}
	authURL = ""
}

//export ts_stop
func ts_stop() C.int {
	mu.Lock()
	defer mu.Unlock()
	stopLocked()
	return 0
}

//export ts_logout
func ts_logout() C.int {
	mu.Lock()
	srv := server
	dir := stateDir
	mu.Unlock()

	if srv != nil {
		if lc, err := srv.LocalClient(); err == nil {
			ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
			_ = lc.Logout(ctx)
			cancel()
		}
	}

	mu.Lock()
	stopLocked()
	if dir != "" {
		_ = os.Remove(filepath.Join(dir, "tailscaled.state"))
	}
	mu.Unlock()
	return 0
}

//export ts_status_json
func ts_status_json() *C.char {
	mu.Lock()
	srv := server
	errStr := lastError
	cachedAuthURL := authURL
	mu.Unlock()

	resp := StatusResponse{
		State:   "Stopped",
		AuthURL: cachedAuthURL,
		Error:   errStr,
		Peers:   []PeerInfo{},
	}

	if srv != nil {
		lc, err := srv.LocalClient()
		if err != nil {
			resp.State = "Starting"
		} else {
			ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
			st, err := lc.Status(ctx)
			cancel()
			if err != nil {
				resp.State = "Starting"
			} else {
				resp.State = st.BackendState
				if st.AuthURL != "" {
					resp.AuthURL = st.AuthURL
				}
				if st.Self != nil {
					resp.SelfName = st.Self.HostName
					if len(st.Self.TailscaleIPs) > 0 {
						resp.SelfIP = st.Self.TailscaleIPs[0].String()
					}
				}
				for _, p := range st.Peer {
					if p == nil || len(p.TailscaleIPs) == 0 {
						continue
					}
					ip4 := ""
					for _, addr := range p.TailscaleIPs {
						if addr.Is4() {
							ip4 = addr.String()
							break
						}
					}
					if ip4 == "" {
						ip4 = p.TailscaleIPs[0].String()
					}
					resp.Peers = append(resp.Peers, PeerInfo{
						Name:    p.HostName,
						DNSName: strings.TrimSuffix(p.DNSName, "."),
						IP:      ip4,
						OS:      p.OS,
						Online:  p.Online,
					})
				}
				sort.Slice(resp.Peers, func(i, j int) bool {
					if resp.Peers[i].Online != resp.Peers[j].Online {
						return resp.Peers[i].Online
					}
					return strings.ToLower(resp.Peers[i].Name) < strings.ToLower(resp.Peers[j].Name)
				})
			}
		}
	}

	b, _ := json.Marshal(resp)
	return C.CString(string(b))
}

func (t *hostTunnel) close() {
	if t.cancel != nil {
		t.cancel()
	}
	for _, l := range t.listeners {
		_ = l.Close()
	}
}

func tunnelKey(targetHost string, basePort int) string {
	return fmt.Sprintf("%s:%d", strings.ToLower(strings.TrimSpace(targetHost)), basePort)
}

//export ts_ensure_tunnel
func ts_ensure_tunnel(cTargetHost *C.char, cBasePort C.int) *C.char {
	if cTargetHost == nil {
		return C.CString("")
	}
	targetHost := strings.TrimSpace(C.GoString(cTargetHost))
	basePort := int(cBasePort)
	if basePort <= 0 {
		basePort = 47989
	}
	key := tunnelKey(targetHost, basePort)

	mu.Lock()
	srv := server
	if existing, ok := tunnels[key]; ok {
		lip := existing.localIP
		mu.Unlock()
		return C.CString(lip)
	}
	if srv == nil {
		mu.Unlock()
		return C.CString("")
	}

	slot := nextSlot
	nextSlot++
	if nextSlot > 250 {
		nextSlot = 2
	}
	localIP := fmt.Sprintf("127.0.0.%d", slot)
	if probe, err := net.Listen("tcp", localIP+":0"); err != nil {
		localIP = "127.0.0.1"
	} else {
		_ = probe.Close()
	}

	ctx, cancel := context.WithCancel(context.Background())
	tun := &hostTunnel{
		targetHost: targetHost,
		basePort:   basePort,
		localIP:    localIP,
		cancel:     cancel,
	}

	offset := basePort - 47989
	tcpPorts := []int{47984 + offset, 47989 + offset, 48010 + offset}
	udpPorts := []int{47998 + offset, 47999 + offset, 48000 + offset, 48002 + offset, 48010 + offset}

	for _, p := range tcpPorts {
		ln, err := net.Listen("tcp", fmt.Sprintf("%s:%d", localIP, p))
		if err != nil {
			continue
		}
		tun.listeners = append(tun.listeners, ln)
		go serveTCP(ctx, srv, ln, net.JoinHostPort(targetHost, fmt.Sprintf("%d", p)))
	}

	for _, p := range udpPorts {
		addr, err := net.ResolveUDPAddr("udp", fmt.Sprintf("%s:%d", tun.localIP, p))
		if err != nil {
			continue
		}
		pc, err := net.ListenUDP("udp", addr)
		if err != nil {
			continue
		}
		tun.listeners = append(tun.listeners, pc)
		go serveUDP(ctx, srv, pc, net.JoinHostPort(targetHost, fmt.Sprintf("%d", p)))
	}

	tunnels[key] = tun
	lip := tun.localIP
	mu.Unlock()

	return C.CString(lip)
}

func serveTCP(ctx context.Context, srv *tsnet.Server, ln net.Listener, remoteAddr string) {
	for {
		clientConn, err := ln.Accept()
		if err != nil {
			return
		}
		go func(c net.Conn) {
			defer c.Close()
			dialCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
			remoteConn, err := srv.Dial(dialCtx, "tcp", remoteAddr)
			cancel()
			if err != nil {
				return
			}
			defer remoteConn.Close()

			done := make(chan struct{}, 2)
			go func() {
				_, _ = io.Copy(remoteConn, c)
				done <- struct{}{}
			}()
			go func() {
				_, _ = io.Copy(c, remoteConn)
				done <- struct{}{}
			}()
			select {
			case <-done:
			case <-ctx.Done():
			}
		}(clientConn)
	}
}

func serveUDP(ctx context.Context, srv *tsnet.Server, pc *net.UDPConn, remoteAddr string) {
	var flowMu sync.Mutex
	flows := make(map[string]*udpFlow)

	// Reap idle UDP flows
	go func() {
		ticker := time.NewTicker(30 * time.Second)
		defer ticker.Stop()
		for {
			select {
			case <-ctx.Done():
				flowMu.Lock()
				for k, f := range flows {
					_ = f.tsConn.Close()
					delete(flows, k)
				}
				flowMu.Unlock()
				return
			case <-ticker.C:
				now := time.Now()
				flowMu.Lock()
				for k, f := range flows {
					if now.Sub(f.lastSeen) > 90*time.Second {
						_ = f.tsConn.Close()
						delete(flows, k)
					}
				}
				flowMu.Unlock()
			}
		}
	}()

	buf := make([]byte, 65535)
	for {
		n, clientAddr, err := pc.ReadFromUDP(buf)
		if err != nil {
			return
		}
		payload := make([]byte, n)
		copy(payload, buf[:n])

		cKey := clientAddr.String()
		flowMu.Lock()
		f, ok := flows[cKey]
		if ok {
			f.lastSeen = time.Now()
		}
		flowMu.Unlock()

		if !ok {
			dialCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
			tsConn, err := srv.Dial(dialCtx, "udp", remoteAddr)
			cancel()
			if err != nil {
				continue
			}
			f = &udpFlow{
				tsConn:   tsConn,
				lastSeen: time.Now(),
			}
			flowMu.Lock()
			flows[cKey] = f
			flowMu.Unlock()

			go func(flow *udpFlow, targetClient *net.UDPAddr, key string) {
				rbuf := make([]byte, 65535)
				for {
					rn, rerr := flow.tsConn.Read(rbuf)
					if rerr != nil {
						flowMu.Lock()
						delete(flows, key)
						flowMu.Unlock()
						_ = flow.tsConn.Close()
						return
					}
					flowMu.Lock()
					flow.lastSeen = time.Now()
					flowMu.Unlock()
					_, _ = pc.WriteToUDP(rbuf[:rn], targetClient)
				}
			}(f, clientAddr, cKey)
		}

		_, _ = f.tsConn.Write(payload)
	}
}

//export ts_remove_tunnel
func ts_remove_tunnel(cTargetHost *C.char) C.int {
	if cTargetHost == nil {
		return -1
	}
	target := strings.ToLower(strings.TrimSpace(C.GoString(cTargetHost)))
	mu.Lock()
	defer mu.Unlock()
	for k, tun := range tunnels {
		if strings.ToLower(tun.targetHost) == target {
			tun.close()
			delete(tunnels, k)
		}
	}
	return 0
}

//export ts_free_string
func ts_free_string(s *C.char) {
	if s != nil {
		C.free(unsafe.Pointer(s))
	}
}

func main() {}
