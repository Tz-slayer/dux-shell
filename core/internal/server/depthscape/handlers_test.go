package depthscape

import (
	"context"
	"encoding/json"
	"net"
	"testing"

	"github.com/duxlabs-dev/dux-go/ipc"
)

func handle(t *testing.T, m *Manager, req ipc.Request) ipc.Response[State] {
	t.Helper()
	server, client := net.Pipe()
	defer server.Close()
	defer client.Close()

	go HandleRequest(context.Background(), ipc.NewConnWriter(server), req, m)

	var response ipc.Response[State]
	if err := json.NewDecoder(client).Decode(&response); err != nil {
		t.Fatal(err)
	}
	return response
}

func TestHandleAnalyzePlumbsParamsIntoTheQueue(t *testing.T) {
	m := newManager(func(ctx context.Context, req Request) (json.RawMessage, error) {
		return json.RawMessage(`{"maskPath":"/tmp/mask.png"}`), nil
	})
	defer m.Close()

	response := handle(t, m, ipc.Request{ID: 7, Method: "depthscape.analyze", Params: map[string]any{
		"output":    "DP-1",
		"wallpaper": wallpaper(t),
		"threshold": 0.4,
		"feather":   0.1,
		"model":     "base",
	}})
	if response.Error != "" {
		t.Fatal(response.Error)
	}
	if response.ID != 7 || response.Result == nil {
		t.Fatalf("unexpected response %+v", response)
	}
	request := response.Result.Outputs["DP-1"].Request
	if request.Output != "DP-1" || request.Threshold != 0.4 || request.Feather != 0.1 || request.Model != "base" {
		t.Fatalf("params were not plumbed through: %+v", request)
	}
}

func TestHandleAnalyzeDefaultsDepthParams(t *testing.T) {
	m := newManager(func(ctx context.Context, req Request) (json.RawMessage, error) {
		return json.RawMessage(`{"maskPath":"/tmp/mask.png"}`), nil
	})
	defer m.Close()

	response := handle(t, m, ipc.Request{ID: 1, Method: "depthscape.analyze", Params: map[string]any{
		"output":    "DP-1",
		"wallpaper": wallpaper(t),
	}})
	if response.Error != "" || response.Result == nil {
		t.Fatalf("unexpected response %+v", response)
	}
	request := response.Result.Outputs["DP-1"].Request
	if request.Threshold != 0.3 || request.Feather != 0.08 || request.Model != "small" {
		t.Fatalf("unexpected defaults: %+v", request)
	}
	if request.Spatial || request.SpatialModel != defaultSpatialModel {
		t.Fatalf("unexpected spatial defaults: %+v", request)
	}
}

func TestHandleAnalyzePlumbsSpatialParams(t *testing.T) {
	m := newManager(func(ctx context.Context, req Request) (json.RawMessage, error) {
		return json.RawMessage(`{"maskPath":"/tmp/mask.png"}`), nil
	})
	defer m.Close()

	response := handle(t, m, ipc.Request{ID: 9, Method: "depthscape.analyze", Params: map[string]any{
		"output":       "DP-1",
		"wallpaper":    wallpaper(t),
		"spatial":      true,
		"spatialModel": "birefnet-lite",
	}})
	if response.Error != "" || response.Result == nil {
		t.Fatalf("unexpected response %+v", response)
	}
	request := response.Result.Outputs["DP-1"].Request
	if !request.Spatial || request.SpatialModel != "birefnet-lite" {
		t.Fatalf("spatial params were not plumbed through: %+v", request)
	}
}

func TestSubmitRejectsUnknownSpatialModel(t *testing.T) {
	m := newManager(func(ctx context.Context, req Request) (json.RawMessage, error) {
		return json.RawMessage(`{"maskPath":"/tmp/mask.png"}`), nil
	})
	defer m.Close()

	err := m.Submit(Request{Output: "DP-1", Wallpaper: wallpaper(t), Threshold: 0.3, Feather: 0.08, Model: "small", Spatial: true, SpatialModel: "nope"})
	if err == nil {
		t.Fatal("expected an invalid spatial model error")
	}
}

func TestHandleRejectsUnknownMethod(t *testing.T) {
	m := newManager(func(context.Context, Request) (json.RawMessage, error) {
		return nil, nil
	})
	defer m.Close()

	response := handle(t, m, ipc.Request{ID: 3, Method: "depthscape.nope"})
	if response.Error == "" || response.ID != 3 {
		t.Fatalf("unexpected response %+v", response)
	}
}
