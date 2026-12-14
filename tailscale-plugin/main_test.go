package main

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"tailscale.com/tsnet"
)

func TestTsnetStartRelativeDir(t *testing.T) {
	dir := filepath.Join(t.TempDir(), "tailscale")
	if err := os.MkdirAll(dir, 0o700); err != nil {
		t.Fatalf("MkdirAll failed: %v", err)
	}
	srv := &tsnet.Server{
		Dir:      dir,
		Hostname: "moonlight-test",
		Logf:     t.Logf,
	}
	done := make(chan error, 1)
	go func() {
		done <- srv.Start()
	}()
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("srv.Start() failed: %v", err)
		}
		_ = srv.Close()
	case <-time.After(10 * time.Second):
		_ = srv.Close()
		t.Fatalf("srv.Start() timed out")
	}
}
