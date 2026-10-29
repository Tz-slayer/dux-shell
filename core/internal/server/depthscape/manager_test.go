package depthscape

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"sync/atomic"
	"testing"
	"time"
)

func wallpaper(t *testing.T) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), "wallpaper.png")
	if err := os.WriteFile(path, []byte("image"), 0600); err != nil {
		t.Fatal(err)
	}
	return path
}
func waitFor(t *testing.T, m *Manager, output, status string) OutputState {
	t.Helper()
	deadline := time.After(2 * time.Second)
	for {
		state := m.GetState().Outputs[output]
		if state.Status == status {
			return state
		}
		select {
		case <-deadline:
			t.Fatalf("waiting for %s, got %s", status, state.Status)
		default:
			time.Sleep(time.Millisecond)
		}
	}
}
func TestSupersededJobCannotPublishStaleResult(t *testing.T) {
	started := make(chan struct{}, 1)
	var calls atomic.Int32
	m := newManager(func(ctx context.Context, req Request) (json.RawMessage, error) {
		if calls.Add(1) == 1 {
			started <- struct{}{}
			<-ctx.Done()
			// Even a non-cooperative engine's late success must be discarded.
			return json.RawMessage(`{"maskPath":"/stale"}`), nil
		}
		return json.RawMessage(`{"maskPath":"/new"}`), nil
	})
	defer m.Close()
	req := Request{Output: "DP-1", Wallpaper: wallpaper(t), Model: "small", Threshold: 0.3, Feather: 0.08}
	if err := m.Submit(req); err != nil {
		t.Fatal(err)
	}
	<-started
	req.Threshold = 0.4
	if err := m.Submit(req); err != nil {
		t.Fatal(err)
	}
	state := waitFor(t, m, "DP-1", "ready")
	if string(state.Result) != `{"maskPath":"/new"}` || state.Request.Threshold != 0.4 {
		t.Fatalf("stale result published: %+v", state)
	}
}
func TestCancelRemovesOutputAndStopsJob(t *testing.T) {
	started := make(chan struct{})
	cancelled := make(chan struct{})
	m := newManager(func(ctx context.Context, _ Request) (json.RawMessage, error) {
		close(started)
		<-ctx.Done()
		close(cancelled)
		return nil, ctx.Err()
	})
	defer m.Close()
	if err := m.Submit(Request{Output: "DP-1", Wallpaper: wallpaper(t), Model: "small"}); err != nil {
		t.Fatal(err)
	}
	<-started
	m.Cancel("DP-1")
	select {
	case <-cancelled:
	case <-time.After(2 * time.Second):
		t.Fatal("worker not cancelled")
	}
	if _, ok := m.GetState().Outputs["DP-1"]; ok {
		t.Fatal("cancelled output remains")
	}
}
func TestInvalidRequestsAreRejected(t *testing.T) {
	m := newManager(func(context.Context, Request) (json.RawMessage, error) {
		t.Fatal("unexpected execution")
		return nil, nil
	})
	defer m.Close()
	req := Request{Output: "DP-1", Wallpaper: wallpaper(t), Model: "small"}
	for _, mutate := range []func(*Request){func(r *Request) { r.Output = "" }, func(r *Request) { r.Wallpaper = "relative" }, func(r *Request) { r.Model = "../model" }, func(r *Request) { r.Threshold = 2 }, func(r *Request) { r.Feather = -1 }} {
		invalid := req
		mutate(&invalid)
		if err := m.Submit(invalid); err == nil {
			t.Fatalf("accepted invalid request: %+v", invalid)
		}
	}
}
func TestExecuteParsesEngineOutput(t *testing.T) {
	script := filepath.Join(t.TempDir(), "engine")
	if err := os.WriteFile(script, []byte("#!/bin/sh\nprintf '%s\\n' '{\"maskPath\":\"/tmp/mask.png\"}'\n"), 0700); err != nil {
		t.Fatal(err)
	}
	result, err := execute(context.Background(), script, nil)
	if err != nil || string(result) != `{"maskPath":"/tmp/mask.png"}` {
		t.Fatalf("result=%s err=%v", result, err)
	}
}
