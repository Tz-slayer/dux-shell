package depthscape

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestManagerAnalyzeAndCancel(t *testing.T) {
	tmp := t.TempDir()
	wp := filepath.Join(tmp, "wall.png")
	require.NoError(t, os.WriteFile(wp, []byte("png"), 0o644))

	started := make(chan struct{}, 1)
	allowFinish := make(chan struct{})
	mgr := NewManager(
		func(ctx context.Context, req AnalyzeRequest) (json.RawMessage, error) {
			started <- struct{}{}
			select {
			case <-ctx.Done():
				return nil, ctx.Err()
			case <-allowFinish:
				return json.RawMessage(`{"maskPath":"/tmp/mask.png"}`), nil
			}
		},
		nil,
	)
	defer mgr.Close()

	require.NoError(t, mgr.Submit(AnalyzeRequest{
		Output:    "DP-1",
		Wallpaper: wp,
		Threshold: 0.3,
		Feather:   0.08,
		Model:     "small",
	}))
	<-started
	close(allowFinish)

	require.Eventually(t, func() bool {
		st := mgr.GetState()
		return st.Outputs["DP-1"].Status == "ready"
	}, 2*time.Second, 10*time.Millisecond)

	st := mgr.GetState()
	assert.Contains(t, string(st.Outputs["DP-1"].Result), "mask.png")

	mgr.Cancel("DP-1")
	assert.Empty(t, mgr.GetState().Outputs)
}

func TestManagerRejectsRelativeWallpaper(t *testing.T) {
	mgr := NewManager(nil, nil)
	defer mgr.Close()

	err := mgr.Submit(AnalyzeRequest{
		Output:    "DP-1",
		Wallpaper: "relative.png",
		Threshold: 0.3,
		Feather:   0.08,
	})
	require.Error(t, err)
}
