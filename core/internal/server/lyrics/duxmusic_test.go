package lyrics

import (
	"encoding/binary"
	"encoding/json"
	"net"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestDuxMusicClientReceivesAlignedLyricsSlices(t *testing.T) {
	rtDir := t.TempDir()
	instDir := filepath.Join(rtDir, "dux-music", "i-1234")
	require.NoError(t, os.MkdirAll(instDir, 0o755))
	sockPath := filepath.Join(instDir, "s")

	ln, err := net.Listen("unix", sockPath)
	require.NoError(t, err)
	defer ln.Close()

	go func() {
		conn, err := ln.Accept()
		if err != nil {
			return
		}
		defer conn.Close()

		readFrame := func() map[string]any {
			hdr := make([]byte, 4)
			if _, err := conn.Read(hdr); err != nil {
				return nil
			}
			n := binary.BigEndian.Uint32(hdr)
			buf := make([]byte, n)
			if _, err := conn.Read(buf); err != nil {
				return nil
			}
			var m map[string]any
			_ = json.Unmarshal(buf, &m)
			return m
		}
		writeFrame := func(v any) {
			b, _ := json.Marshal(v)
			f := make([]byte, 4+len(b))
			binary.BigEndian.PutUint32(f[:4], uint32(len(b)))
			copy(f[4:], b)
			_, _ = conn.Write(f)
		}

		for range 8 {
			req := readFrame()
			if req == nil {
				return
			}
			switch req["method"] {
			case "hello":
				writeFrame(map[string]any{"kind": "response", "id": req["id"], "ok": true})
			case "subscribe":
				writeFrame(map[string]any{"kind": "response", "id": req["id"], "ok": true})
				writeFrame(map[string]any{
					"kind": "event",
					"snapshot": map[string]any{
						"instanceId":     "i-1234",
						"viewEpoch":      "1",
						"trackId":        "trk-1",
						"lyricsRevision": "rev-1",
						"metadata":       map[string]any{"title": "Test Song"},
						"lyrics": map[string]any{
							"state":                "ready",
							"documentExportStatus": "ready",
							"tracks": map[string]any{
								"original.enhanced": map[string]any{
									"summary": map[string]any{"availability": "present", "lineCount": 1, "timing": "word"},
								},
								"translation.standard": map[string]any{
									"summary": map[string]any{"availability": "present", "lineCount": 1, "timing": "line"},
								},
							},
						},
					},
				})
			case "getLyricsSlice":
				if req["track"] == "original.enhanced" {
					writeFrame(map[string]any{
						"kind": "response", "id": req["id"], "ok": true,
						"trackId": "trk-1", "lyricsRevision": "rev-1",
						"lines": []map[string]any{
							{"startMs": 1000, "endMs": 3000, "text": "hello"},
						},
					})
				} else {
					writeFrame(map[string]any{
						"kind": "response", "id": req["id"], "ok": true,
						"trackId": "trk-1", "lyricsRevision": "rev-1",
						"lines": []map[string]any{
							{"startMs": 1000, "endMs": 3000, "text": "你好"},
						},
					})
				}
			}
		}
	}()

	client := NewDuxMusicClient(rtDir)
	defer client.Close()

	require.Eventually(t, func() bool {
		_, ok := client.CurrentResult("Test Song")
		return ok
	}, 2*time.Second, 20*time.Millisecond)

	res, ok := client.CurrentResult("Test Song")
	require.True(t, ok)
	assert.True(t, res.Found)
	require.Len(t, res.Synced, 1)
	assert.Equal(t, "hello", res.Synced[0].Text)
	assert.Equal(t, "你好", res.Synced[0].Translation)
}
