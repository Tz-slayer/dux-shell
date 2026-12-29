package lyrics

import (
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/duxlabs-dev/dux-shell/core/internal/server/pubsub"
	"github.com/fsnotify/fsnotify"
)

const (
	maxDuxFrameBytes = 1024 * 1024
	rescanDelay      = 50 * time.Millisecond
)

type SnapshotState struct {
	DuxMusicConnected bool   `json:"duxMusicConnected"`
	Revision          uint64 `json:"revision,omitempty"`
	Title             string `json:"title,omitempty"`
}

type LyricWord struct {
	Start float64 `json:"t"`
	End   float64 `json:"e,omitempty"`
	Text  string  `json:"x"`
}

type LyricReading struct {
	From  int         `json:"from"`
	To    int         `json:"to"`
	Text  string      `json:"x"`
	Words []LyricWord `json:"w,omitempty"`
}

type LyricLine struct {
	Start         float64        `json:"t"`
	End           float64        `json:"e,omitempty"`
	Text          string         `json:"x"`
	Words         []LyricWord    `json:"w,omitempty"`
	Translation   string         `json:"translation,omitempty"`
	Pronunciation string         `json:"pronunciation,omitempty"`
	Voice         string         `json:"voice,omitempty"`
	Background    bool           `json:"background,omitempty"`
	Group         int            `json:"group,omitempty"`
	Readings      []LyricReading `json:"readings,omitempty"`
}

type LyricsPayload struct {
	Found             bool                             `json:"found"`
	Source            string                           `json:"source"`
	Cached            bool                             `json:"cached"`
	Attribution       corelyrics.Attribution           `json:"attribution,omitzero"`
	Synced            []LyricLine                      `json:"synced"`
	Plain             string                           `json:"plain"`
	Instrumental      bool                             `json:"instrumental"`
	Voices            map[string]corelyrics.Voice      `json:"voices,omitempty"`
	DuxMusicConnected bool                             `json:"duxMusicConnected,omitempty"`
	DuxMusicPending   bool                             `json:"duxMusicPending,omitempty"`
}

type sliceRole int

const (
	roleOriginal sliceRole = iota
	roleTranslation
	rolePronunciation
)

type sliceTarget struct {
	role             sliceRole
	trackName        string
	providerOffsetMs int64
	expectedLines    int
	isPlainText      bool
	lines            []LyricLine
	done             bool
}

type DuxMusicClient struct {
	runtimeDir string
	broker     pubsub.Broker[SnapshotState]
	watcher    *fsnotify.Watcher
	stopOnce   sync.Once
	stopCh     chan struct{}
	rescanCh   chan struct{}

	mu              sync.Mutex
	conn            net.Conn
	connectedSock   string
	helloDone       bool
	nextReqID       int
	instanceID      string
	viewEpoch       string
	trackID         string
	lyricsRev       string
	activeTitle     string
	lyricsState     string
	userOffsetMs    int64
	instrumental    bool
	providerNoLyric bool
	pendingFetchKey string
	readyFetchKey   string
	readyRevision   uint64
	targets         []sliceTarget
	inFlight        map[string]int
	latestResult    *LyricsPayload
}

func NewDuxMusicClient(runtimeDir string) *DuxMusicClient {
	if runtimeDir == "" {
		runtimeDir = os.Getenv("XDG_RUNTIME_DIR")
	}
	w, _ := fsnotify.NewWatcher()
	c := &DuxMusicClient{
		runtimeDir: runtimeDir,
		watcher:    w,
		stopCh:     make(chan struct{}),
		rescanCh:   make(chan struct{}, 1),
		nextReqID:  1,
		inFlight:   make(map[string]int),
	}
	c.updateWatches()
	c.scanForEndpoint()
	go c.watchLoop()
	return c
}

func (c *DuxMusicClient) Close() {
	c.stopOnce.Do(func() {
		close(c.stopCh)
		if c.watcher != nil {
			_ = c.watcher.Close()
		}
		c.disconnect()
		c.broker.Close()
	})
}

func (c *DuxMusicClient) Subscribe(id string) chan SnapshotState {
	return c.broker.Subscribe(id)
}

func (c *DuxMusicClient) Unsubscribe(id string, ch <-chan SnapshotState) {
	c.broker.Unsubscribe(id, ch)
}

func (c *DuxMusicClient) Snapshot() SnapshotState {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.conn == nil || !c.helloDone {
		return SnapshotState{DuxMusicConnected: false}
	}
	return SnapshotState{
		DuxMusicConnected: true,
		Revision:          c.readyRevision,
		Title:             c.activeTitle,
	}
}

func (c *DuxMusicClient) IsConnected() bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.conn != nil && c.helloDone
}

func (c *DuxMusicClient) IsLoading() bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.conn == nil || !c.helloDone || c.trackID == "" {
		return false
	}
	return c.lyricsState == "loading" || len(c.inFlight) > 0
}

func (c *DuxMusicClient) CurrentResult(expectedTitle string) (*LyricsPayload, bool) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.conn == nil || !c.helloDone || c.latestResult == nil {
		return nil, false
	}
	if !titlesMatch(c.activeTitle, expectedTitle) {
		return nil, false
	}
	cp := *c.latestResult
	return &cp, true
}

func titlesMatch(activeTitle, expectedTitle string) bool {
	at := strings.ToLower(strings.TrimSpace(activeTitle))
	et := strings.ToLower(strings.TrimSpace(expectedTitle))
	if et == "" || at == "" {
		return true
	}
	return at == et || strings.Contains(at, et) || strings.Contains(et, at)
}

func (c *DuxMusicClient) triggerRescan() {
	select {
	case c.rescanCh <- struct{}{}:
	default:
	}
}

func (c *DuxMusicClient) watchLoop() {
	var timer *time.Timer
	var timerC <-chan time.Time
	for {
		select {
		case <-c.stopCh:
			if timer != nil {
				timer.Stop()
			}
			return
		case _, ok := <-func() <-chan fsnotify.Event {
			if c.watcher != nil {
				return c.watcher.Events
			}
			return nil
		}():
			if !ok {
				return
			}
			c.triggerRescan()
		case <-c.rescanCh:
			if timer == nil {
				timer = time.NewTimer(rescanDelay)
				timerC = timer.C
			} else {
				if !timer.Stop() {
					select {
					case <-timer.C:
					default:
					}
				}
				timer.Reset(rescanDelay)
			}
		case <-timerC:
			timerC = nil
			timer = nil
			c.updateWatches()
			c.scanForEndpoint()
		}
	}
}

func isSafeOwnedNode(path string, expectedMode os.FileMode) bool {
	info, err := os.Lstat(path)
	if err != nil {
		return false
	}
	if info.Mode()&os.ModeType != expectedMode {
		return false
	}
	st, ok := info.Sys().(*syscall.Stat_t)
	return ok && int(st.Uid) == os.Getuid()
}

func (c *DuxMusicClient) updateWatches() {
	if c.watcher == nil || c.runtimeDir == "" {
		return
	}
	_ = c.watcher.Add(c.runtimeDir)
	duxPath := filepath.Join(c.runtimeDir, "dux-music")
	if isSafeOwnedNode(duxPath, os.ModeDir) {
		_ = c.watcher.Add(duxPath)
		entries, err := os.ReadDir(duxPath)
		if err == nil {
			for _, e := range entries {
				if e.IsDir() && strings.HasPrefix(e.Name(), "i-") {
					_ = c.watcher.Add(filepath.Join(duxPath, e.Name()))
				}
			}
		}
	}
}

func (c *DuxMusicClient) scanForEndpoint() {
	if c.runtimeDir == "" {
		return
	}
	duxDir := filepath.Join(c.runtimeDir, "dux-music")
	if !isSafeOwnedNode(duxDir, os.ModeDir) {
		c.disconnect()
		return
	}

	entries, err := os.ReadDir(duxDir)
	if err != nil {
		return
	}

	var chosenSock string
	var newestTime time.Time
	for _, entry := range entries {
		if !strings.HasPrefix(entry.Name(), "i-") {
			continue
		}
		instDir := filepath.Join(duxDir, entry.Name())
		manifestPath := filepath.Join(instDir, "observation-v1.json")
		sockPath := filepath.Join(instDir, "s")
		if !isSafeOwnedNode(instDir, os.ModeDir) || !isSafeOwnedNode(sockPath, os.ModeSocket) {
			continue
		}
		resolved := sockPath
		deadPid := false
		if isSafeOwnedNode(manifestPath, 0) {
			if body, err := os.ReadFile(manifestPath); err == nil {
				var mf struct {
					PID      int    `json:"pid"`
					Endpoint string `json:"endpoint"`
				}
				if json.Unmarshal(body, &mf) == nil {
					if mf.PID > 0 && syscall.Kill(mf.PID, 0) == syscall.ESRCH {
						deadPid = true
					}
					if mf.Endpoint == sockPath {
						resolved = mf.Endpoint
					}
				}
			}
		}
		if deadPid {
			continue
		}
		info, err := os.Stat(instDir)
		if err == nil && (chosenSock == "" || info.ModTime().After(newestTime)) {
			newestTime = info.ModTime()
			chosenSock = resolved
		}
	}

	if chosenSock == "" {
		c.disconnect()
		return
	}

	c.mu.Lock()
	alreadyConnected := c.conn != nil && c.connectedSock == chosenSock
	c.mu.Unlock()
	if alreadyConnected {
		return
	}
	c.connectToEndpoint(chosenSock)
}

func (c *DuxMusicClient) disconnect() {
	c.mu.Lock()
	wasConnected := c.conn != nil && c.helloDone
	if c.conn != nil {
		_ = c.conn.Close()
		c.conn = nil
	}
	c.connectedSock = ""
	c.helloDone = false
	c.instanceID = ""
	c.viewEpoch = ""
	c.trackID = ""
	c.lyricsRev = ""
	c.activeTitle = ""
	c.lyricsState = ""
	c.pendingFetchKey = ""
	c.readyFetchKey = ""
	c.targets = nil
	c.inFlight = make(map[string]int)
	c.latestResult = nil
	c.mu.Unlock()

	if wasConnected {
		c.publishSnapshot()
	}
}

func (c *DuxMusicClient) publishSnapshot() {
	c.broker.PublishLatest(c.Snapshot())
}

func (c *DuxMusicClient) connectToEndpoint(sockPath string) {
	c.disconnect()
	conn, err := net.DialTimeout("unix", sockPath, time.Second)
	if err != nil {
		c.triggerRescan()
		return
	}

	c.mu.Lock()
	c.conn = conn
	c.connectedSock = sockPath
	c.helloDone = false
	c.mu.Unlock()

	_ = c.sendJSONLocked(conn, map[string]any{
		"v":      1,
		"kind":   "request",
		"id":     "hello_1",
		"method": "hello",
	})
	go c.readLoop(conn)
}

func (c *DuxMusicClient) sendJSONLocked(conn net.Conn, v any) error {
	if conn == nil {
		return errors.New("not connected")
	}
	payload, err := json.Marshal(v)
	if err != nil {
		return err
	}
	frame := make([]byte, 4+len(payload))
	binary.BigEndian.PutUint32(frame[:4], uint32(len(payload)))
	copy(frame[4:], payload)
	_, err = conn.Write(frame)
	return err
}

func (c *DuxMusicClient) readLoop(conn net.Conn) {
	header := make([]byte, 4)
	for {
		if _, err := io.ReadFull(conn, header); err != nil {
			c.mu.Lock()
			sameConn := c.conn == conn
			c.mu.Unlock()
			if sameConn {
				c.disconnect()
				c.triggerRescan()
			}
			return
		}
		frameLen := binary.BigEndian.Uint32(header)
		if frameLen == 0 || frameLen > maxDuxFrameBytes {
			c.disconnect()
			c.triggerRescan()
			return
		}
		body := make([]byte, frameLen)
		if _, err := io.ReadFull(conn, body); err != nil {
			c.disconnect()
			c.triggerRescan()
			return
		}
		c.processFrame(conn, body)
	}
}

type duxFrame struct {
	Kind           string          `json:"kind"`
	ID             string          `json:"id"`
	OK             bool            `json:"ok"`
	Error          *duxErr         `json:"error"`
	Snapshot       json.RawMessage `json:"snapshot"`
	TrackID        string          `json:"trackId"`
	LyricsRevision string          `json:"lyricsRevision"`
	Lines          []duxRawLine    `json:"lines"`
	NextLine       *int            `json:"nextLine"`
}

type duxErr struct {
	Code string `json:"code"`
}

type duxRawWord struct {
	StartMs    int64  `json:"startMs"`
	DurationMs int64  `json:"durationMs"`
	Text       string `json:"text"`
}

type duxRawReading struct {
	From  int          `json:"from"`
	To    int          `json:"to"`
	Text  string       `json:"text"`
	Words []duxRawWord `json:"words"`
}

type duxRawLine struct {
	StartMs    *int64          `json:"startMs"`
	EndMs      *int64          `json:"endMs"`
	Text       *string         `json:"text"`
	Words      []duxRawWord    `json:"words"`
	Voice      string          `json:"voice"`
	Background bool            `json:"background"`
	Readings   []duxRawReading `json:"readings"`
}

type duxSnapshot struct {
	InstanceID     string `json:"instanceId"`
	ViewEpoch      string `json:"viewEpoch"`
	TrackID        string `json:"trackId"`
	LyricsRevision string `json:"lyricsRevision"`
	Metadata       *struct {
		Title string `json:"title"`
	} `json:"metadata"`
	Lyrics *struct {
		State                string `json:"state"`
		DocumentExportStatus string `json:"documentExportStatus"`
		UserOffsetMs         int64  `json:"userOffsetMs"`
		Instrumental         bool   `json:"instrumental"`
		ProviderNoLyric      bool   `json:"providerNoLyric"`
		Tracks               map[string]struct {
			Summary *struct {
				Availability     string `json:"availability"`
				LineCount        int    `json:"lineCount"`
				ProviderOffsetMs int64  `json:"providerOffsetMs"`
				Timing           string `json:"timing"`
			} `json:"summary"`
		} `json:"tracks"`
	} `json:"lyrics"`
}

func (c *DuxMusicClient) processFrame(conn net.Conn, payload []byte) {
	var f duxFrame
	if json.Unmarshal(payload, &f) != nil {
		return
	}
	if f.Kind == "event" {
		if len(f.Snapshot) > 0 {
			c.handleSnapshot(conn, f.Snapshot)
		}
		return
	}
	if f.Kind != "response" {
		return
	}
	if !f.OK {
		if f.ID == "hello_1" && f.Error != nil && f.Error.Code == "NotReady" {
			time.AfterFunc(100*time.Millisecond, func() {
				c.mu.Lock()
				defer c.mu.Unlock()
				if c.conn == conn && !c.helloDone {
					_ = c.sendJSONLocked(conn, map[string]any{
						"v":      1,
						"kind":   "request",
						"id":     "hello_1",
						"method": "hello",
					})
				}
			})
			return
		}
		c.mu.Lock()
		if _, ok := c.inFlight[f.ID]; ok {
			delete(c.inFlight, f.ID)
			c.pendingFetchKey = ""
		}
		c.mu.Unlock()
		return
	}

	if f.ID == "hello_1" {
		c.mu.Lock()
		if c.conn != conn {
			c.mu.Unlock()
			return
		}
		c.helloDone = true
		_ = c.sendJSONLocked(conn, map[string]any{
			"v":      1,
			"kind":   "request",
			"id":     "sub_1",
			"method": "subscribe",
			"topics": []string{"snapshot", "lyrics"},
		})
		c.mu.Unlock()
		c.publishSnapshot()
		return
	}

	if len(f.Snapshot) > 0 {
		c.handleSnapshot(conn, f.Snapshot)
		return
	}

	c.handleSliceResponse(conn, f)
}

func (c *DuxMusicClient) handleSnapshot(conn net.Conn, raw []byte) {
	var snap duxSnapshot
	if json.Unmarshal(raw, &snap) != nil {
		return
	}

	c.mu.Lock()
	if c.conn != conn {
		c.mu.Unlock()
		return
	}
	c.instanceID = snap.InstanceID
	c.viewEpoch = snap.ViewEpoch
	var nextTitle string
	if snap.Metadata != nil {
		nextTitle = snap.Metadata.Title
	}
	nextState := "none"
	docExportStatus := "ready"
	var nextOffset int64
	var nextInstrumental, nextNoLyric bool
	if snap.Lyrics != nil {
		if snap.Lyrics.State != "" {
			nextState = snap.Lyrics.State
		}
		if snap.Lyrics.DocumentExportStatus != "" {
			docExportStatus = snap.Lyrics.DocumentExportStatus
		}
		nextOffset = snap.Lyrics.UserOffsetMs
		nextInstrumental = snap.Lyrics.Instrumental
		nextNoLyric = snap.Lyrics.ProviderNoLyric
	}

	trackChanged := snap.TrackID != c.trackID
	offsetChanged := nextOffset != c.userOffsetMs
	stateChanged := nextState != c.lyricsState || nextTitle != c.activeTitle

	c.trackID = snap.TrackID
	c.lyricsRev = snap.LyricsRevision
	c.activeTitle = nextTitle
	c.lyricsState = nextState
	c.userOffsetMs = nextOffset
	c.instrumental = nextInstrumental
	c.providerNoLyric = nextNoLyric

	if trackChanged {
		c.inFlight = make(map[string]int)
		c.targets = nil
		c.pendingFetchKey = ""
		c.readyFetchKey = ""
		c.latestResult = nil
	}

	if c.trackID == "" {
		c.mu.Unlock()
		if trackChanged || stateChanged {
			c.publishSnapshot()
		}
		return
	}

	fetchKey := fmt.Sprintf("%s|%s|%d", c.trackID, c.lyricsRev, c.userOffsetMs)
	if nextState != "ready" || (!nextInstrumental && !nextNoLyric && docExportStatus != "ready") {
		if nextState == "failed" || nextState == "none" || docExportStatus == "limitExceeded" || docExportStatus == "invalidData" {
			c.latestResult = nil
			c.readyFetchKey = ""
			c.pendingFetchKey = ""
		}
		c.mu.Unlock()
		if trackChanged || stateChanged {
			c.publishSnapshot()
		}
		return
	}

	if fetchKey == c.readyFetchKey || (fetchKey == c.pendingFetchKey && !offsetChanged && len(c.inFlight) > 0) {
		c.mu.Unlock()
		return
	}

	if nextInstrumental {
		c.inFlight = make(map[string]int)
		c.targets = nil
		c.latestResult = &LyricsPayload{
			Found:             true,
			Instrumental:      true,
			DuxMusicConnected: true,
			Source:            "dux-music",
			Synced:            []LyricLine{},
			Attribution:       corelyrics.Attribution{Name: "Dux Music"},
		}
		c.pendingFetchKey = fetchKey
		c.readyFetchKey = fetchKey
		c.readyRevision++
		c.mu.Unlock()
		c.publishSnapshot()
		return
	}

	if snap.Lyrics == nil || snap.Lyrics.Tracks == nil {
		c.mu.Unlock()
		return
	}

	pickBest := func(role sliceRole, primary, fallback string) (sliceTarget, bool) {
		for _, name := range []string{primary, fallback} {
			t, ok := snap.Lyrics.Tracks[name]
			if !ok || t.Summary == nil || t.Summary.Availability != "present" || t.Summary.LineCount <= 0 {
				continue
			}
			return sliceTarget{
				role:             role,
				trackName:        name,
				providerOffsetMs: t.Summary.ProviderOffsetMs,
				expectedLines:    t.Summary.LineCount,
				isPlainText:      t.Summary.Timing == "plainText",
			}, true
		}
		return sliceTarget{}, false
	}

	c.inFlight = make(map[string]int)
	c.targets = nil
	if orig, ok := pickBest(roleOriginal, "original.enhanced", "original.standard"); ok {
		c.targets = append(c.targets, orig)
	}
	if trans, ok := pickBest(roleTranslation, "translation.enhanced", "translation.standard"); ok {
		c.targets = append(c.targets, trans)
	}
	if roma, ok := pickBest(rolePronunciation, "romanization.enhanced", "romanization.standard"); ok {
		c.targets = append(c.targets, roma)
	}

	if len(c.targets) == 0 {
		if nextNoLyric {
			c.latestResult = &LyricsPayload{
				Found:             false,
				DuxMusicConnected: true,
				Source:            "dux-music",
				Synced:            []LyricLine{},
			}
			c.pendingFetchKey = fetchKey
			c.readyFetchKey = fetchKey
			c.readyRevision++
			c.mu.Unlock()
			c.publishSnapshot()
			return
		}
		c.mu.Unlock()
		return
	}

	c.pendingFetchKey = fetchKey
	for i := range c.targets {
		c.requestNextSliceLocked(i, 0)
	}
	c.mu.Unlock()
}

func (c *DuxMusicClient) requestNextSliceLocked(targetIdx, fromLine int) {
	if targetIdx < 0 || targetIdx >= len(c.targets) || c.conn == nil || !c.helloDone || c.trackID == "" {
		return
	}
	reqID := "sl_" + strconv.Itoa(c.nextReqID)
	c.nextReqID++
	c.inFlight[reqID] = targetIdx
	_ = c.sendJSONLocked(c.conn, map[string]any{
		"v":              1,
		"kind":           "request",
		"id":             reqID,
		"method":         "getLyricsSlice",
		"instanceId":     c.instanceID,
		"viewEpoch":      c.viewEpoch,
		"trackId":        c.trackID,
		"lyricsRevision": c.lyricsRev,
		"track":          c.targets[targetIdx].trackName,
		"fromLine":       fromLine,
		"maxLines":       128,
	})
}

func toSecondsShifted(ms, shiftMs int64) float64 {
	adjusted := ms + shiftMs
	if adjusted <= 0 {
		return 0
	}
	return float64(adjusted) * 0.001
}

func parseWordsArray(raw []duxRawWord, shiftMs int64) []LyricWord {
	if len(raw) == 0 {
		return nil
	}
	out := make([]LyricWord, 0, len(raw))
	for _, w := range raw {
		dur := max(int64(0), w.DurationMs)
		out = append(out, LyricWord{
			Start: toSecondsShifted(w.StartMs, shiftMs),
			End:   toSecondsShifted(w.StartMs+dur, shiftMs),
			Text:  w.Text,
		})
	}
	return out
}

func (c *DuxMusicClient) handleSliceResponse(conn net.Conn, f duxFrame) {
	c.mu.Lock()
	if c.conn != conn {
		c.mu.Unlock()
		return
	}
	targetIdx, ok := c.inFlight[f.ID]
	if !ok {
		c.mu.Unlock()
		return
	}
	delete(c.inFlight, f.ID)
	if targetIdx < 0 || targetIdx >= len(c.targets) {
		c.mu.Unlock()
		return
	}
	if f.TrackID != c.trackID || f.LyricsRevision != c.lyricsRev {
		c.mu.Unlock()
		return
	}

	target := &c.targets[targetIdx]
	shiftMs := target.providerOffsetMs + c.userOffsetMs
	for _, raw := range f.Lines {
		if raw.Text == nil || (raw.StartMs == nil && !target.isPlainText) {
			continue
		}
		line := LyricLine{
			Text:       *raw.Text,
			Voice:      raw.Voice,
			Background: raw.Background,
		}
		if raw.StartMs != nil {
			line.Start = toSecondsShifted(*raw.StartMs, shiftMs)
		}
		if raw.EndMs != nil {
			line.End = toSecondsShifted(*raw.EndMs, shiftMs)
		}
		if words := parseWordsArray(raw.Words, shiftMs); len(words) > 0 {
			var sb strings.Builder
			for _, w := range words {
				sb.WriteString(w.Text)
			}
			if sb.String() == line.Text {
				line.Words = words
			}
		}
		for _, r := range raw.Readings {
			if r.To > r.From && r.Text != "" {
				line.Readings = append(line.Readings, LyricReading{
					From:  r.From,
					To:    r.To,
					Text:  r.Text,
					Words: parseWordsArray(r.Words, shiftMs),
				})
			}
		}
		target.lines = append(target.lines, line)
	}

	if f.NextLine != nil && *f.NextLine > 0 && *f.NextLine < target.expectedLines {
		c.requestNextSliceLocked(targetIdx, *f.NextLine)
		c.mu.Unlock()
		return
	}
	target.done = true

	allDone := true
	for _, t := range c.targets {
		if !t.done {
			allDone = false
			break
		}
	}
	if !allDone {
		c.mu.Unlock()
		return
	}

	c.assembleLocked()
	c.mu.Unlock()
	c.publishSnapshot()
}

func (c *DuxMusicClient) assembleLocked() {
	var origTarget *sliceTarget
	var orig, trans, roma []LyricLine
	for i := range c.targets {
		switch c.targets[i].role {
		case roleOriginal:
			origTarget = &c.targets[i]
			orig = c.targets[i].lines
		case roleTranslation:
			trans = c.targets[i].lines
		case rolePronunciation:
			roma = c.targets[i].lines
		}
	}

	res := LyricsPayload{
		DuxMusicConnected: true,
		Source:            "dux-music",
		Synced:            []LyricLine{},
		Attribution:       corelyrics.Attribution{Name: "Dux Music"},
	}

	if origTarget != nil && origTarget.isPlainText && len(orig) > 0 {
		parts := make([]string, 0, len(orig))
		for _, line := range orig {
			parts = append(parts, line.Text)
		}
		res.Plain = strings.Join(parts, "\n")
	} else if len(orig) > 0 {
		currentGroup := 0
		mainOrder := 0
		voices := make(map[string]corelyrics.Voice)
		for i, line := range orig {
			if strings.TrimSpace(line.Text) == "" {
				continue
			}
			if !line.Background {
				currentGroup++
				line.Group = currentGroup
				endHint := line.End
				if endHint <= line.Start {
					if i+1 < len(orig) && orig[i+1].Start > line.Start {
						endHint = orig[i+1].Start
					} else {
						endHint = line.Start + 4.0
					}
				}
				if idx := matchByTimeOrIndex(trans, line.Start, endHint, mainOrder, true); idx >= 0 {
					line.Translation = strings.TrimSpace(trans[idx].Text)
				}
				if idx := matchByTimeOrIndex(roma, line.Start, endHint, mainOrder, true); idx >= 0 {
					line.Pronunciation = strings.TrimSpace(roma[idx].Text)
				}
				mainOrder++
			} else {
				if currentGroup > 0 {
					line.Group = currentGroup
				} else {
					line.Group = 1
				}
			}
			if line.Voice != "" {
				if _, ok := voices[line.Voice]; !ok {
					voices[line.Voice] = corelyrics.Voice{Type: corelyrics.VoicePerson}
				}
			}
			res.Synced = append(res.Synced, line)
		}
		if len(voices) > 0 {
			res.Voices = voices
		}
	}

	res.Found = c.instrumental || len(res.Synced) > 0 || res.Plain != ""
	c.latestResult = &res
	c.readyFetchKey = c.pendingFetchKey
	c.readyRevision++
}

func matchByTimeOrIndex(track []LyricLine, startSec, endSec float64, fallbackIdx int, timed bool) int {
	if len(track) == 0 {
		return -1
	}
	if !timed {
		if fallbackIdx >= 0 && fallbackIdx < len(track) {
			return fallbackIdx
		}
		return -1
	}
	queryEnd := endSec
	if queryEnd <= startSec {
		queryEnd = startSec + 4.0
	}
	best := -1
	bestOverlap := 0.0
	for i, cand := range track {
		if cand.Text == "" {
			continue
		}
		cs := cand.Start
		ce := cand.End
		if ce <= cs {
			if i+1 < len(track) && track[i+1].Start > cs {
				ce = track[i+1].Start
			} else {
				ce = cs + 4.0
			}
		}
		overlap := math.Min(queryEnd, ce) - math.Max(startSec, cs)
		if overlap > bestOverlap {
			bestOverlap = overlap
			best = i
		}
	}
	if best >= 0 && bestOverlap > 0 {
		return best
	}
	bestDist := 0.20
	for i, cand := range track {
		if cand.Text == "" {
			continue
		}
		if d := math.Abs(cand.Start - startSec); d < bestDist {
			bestDist = d
			best = i
		}
	}
	return best
}
