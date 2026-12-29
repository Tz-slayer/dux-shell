package lyrics

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/duxlabs-dev/dux-go/ipc"
	"github.com/duxlabs-dev/dux-go/ipc/params"
	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/duxlabs-dev/dux-shell/core/internal/lowprio"
	"github.com/duxlabs-dev/dux-shell/core/internal/plugins"
	"github.com/duxlabs-dev/dux-shell/core/internal/server/models"
	"github.com/duxlabs-dev/dux-shell/core/internal/utils"
)

const pluginPrefix = "plugin_"

type Manager struct {
	client   *corelyrics.Client
	duxMusic *DuxMusicClient
	chosenMu sync.RWMutex
	chosen   map[string]string
}

func NewManager(duxRuntimeDir string) *Manager {
	return &Manager{
		client: corelyrics.New(corelyrics.Options{
			CacheDir:  filepath.Join(utils.XDGCacheHome(), "dms", "lyrics"),
			UserAgent: "DuxShell/1 (+https://github.com/duxlabs-dev/dux-shell)",
			Resolve:   pluginSource,
		}),
		duxMusic: NewDuxMusicClient(duxRuntimeDir),
		chosen:   make(map[string]string),
	}
}

func (m *Manager) Close() {
	if m.duxMusic != nil {
		m.duxMusic.Close()
	}
}

func (m *Manager) Subscribe(id string) chan SnapshotState {
	if m.duxMusic == nil {
		ch := make(chan SnapshotState)
		close(ch)
		return ch
	}
	return m.duxMusic.Subscribe(id)
}

func (m *Manager) Unsubscribe(id string, ch <-chan SnapshotState) {
	if m.duxMusic != nil {
		m.duxMusic.Unsubscribe(id, ch)
	}
}

func (m *Manager) GetState() SnapshotState {
	if m.duxMusic == nil {
		return SnapshotState{}
	}
	return m.duxMusic.Snapshot()
}

var defaultManager = NewManager("")

func DefaultManager() *Manager { return defaultManager }

func HandleRequest(conn *ipc.ConnWriter, req ipc.Request) {
	HandleRequestWithManager(conn, req, defaultManager)
}

func HandleRequestWithManager(conn *ipc.ConnWriter, req ipc.Request, mgr *Manager) {
	if mgr == nil {
		conn.RespondError(req.ID, "lyrics manager not initialized")
		return
	}
	switch req.Method {
	case "lyrics.get":
		handleGet(conn, req, mgr)
	case "lyrics.choices":
		handleChoices(conn, req, mgr)
	case "lyrics.choose":
		handleChoose(conn, req, mgr)
	default:
		conn.RespondError(req.ID, fmt.Sprintf("unknown method: %s", req.Method))
	}
}

func pluginSource(provider corelyrics.Provider) (corelyrics.Source, bool) {
	pluginID, ok := strings.CutPrefix(string(provider), pluginPrefix)
	if !ok {
		return corelyrics.Source{}, false
	}
	manager, err := plugins.NewManager()
	if err != nil {
		return corelyrics.Source{}, false
	}
	plugin, ok := manager.LyricsProvider(pluginID)
	if !ok {
		return corelyrics.Source{}, false
	}
	return corelyrics.Source{
		Attribution: corelyrics.Attribution{Name: plugin.Name, URL: plugin.URL},
		Fetch:       lowPriority(corelyrics.Command(plugin.Command)),
	}, true
}

func lowPriority(fetch corelyrics.Fetcher) corelyrics.Fetcher {
	return func(ctx context.Context, req corelyrics.Request) (*corelyrics.Lyrics, error) {
		var lyrics *corelyrics.Lyrics
		var err error
		lowprio.Run(func() { lyrics, err = fetch(ctx, req) })
		return lyrics, err
	}
}

type ipcRequest struct {
	core             corelyrics.Request
	preferDuxMusic   bool
	isDuxMusicPlayer bool
	allowOnline      bool
}

func parseRequest(args map[string]any) ipcRequest {
	var providers []corelyrics.Provider
	if _, configured := args["providers"]; configured {
		providers = []corelyrics.Provider{}
		for _, id := range params.StringSlice(args, "providers") {
			providers = append(providers, corelyrics.Provider(id))
		}
	}
	allowNet := params.BoolOpt(args, "allowNetwork", false)
	allowOnline := params.BoolOpt(args, "allowOnlineSearch", true)
	return ipcRequest{
		core: corelyrics.Request{
			Title:     params.StringOpt(args, "title", ""),
			Artist:    params.StringOpt(args, "artist", ""),
			Album:     params.StringOpt(args, "album", ""),
			Duration:  time.Duration(params.IntOpt(args, "duration", 0)) * time.Second,
			FileURL:   params.StringOpt(args, "fileUrl", ""),
			CacheOnly: !(allowNet && allowOnline),
			Providers: providers,
		},
		preferDuxMusic:   params.BoolOpt(args, "preferDuxMusic", true),
		isDuxMusicPlayer: params.BoolOpt(args, "isDuxMusicPlayer", false),
		allowOnline:      allowOnline,
	}
}

func trackKey(req corelyrics.Request) string {
	norm := func(s string) string { return strings.Join(strings.Fields(strings.ToLower(s)), " ") }
	payload := norm(req.Artist) + "\n" + norm(req.Title) + "\n" + norm(req.Album) + "\n" + strconv.Itoa(int(req.Duration.Seconds()))
	sum := sha256.Sum256([]byte(payload))
	return hex.EncodeToString(sum[:])
}

func (m *Manager) getOverride(req corelyrics.Request) string {
	m.chosenMu.RLock()
	defer m.chosenMu.RUnlock()
	return m.chosen[trackKey(req)]
}

func (m *Manager) setOverride(req corelyrics.Request, source string) {
	k := trackKey(req)
	m.chosenMu.Lock()
	if source == "" {
		delete(m.chosen, k)
	} else {
		m.chosen[k] = source
	}
	m.chosenMu.Unlock()
}

func convertCoreResult(r *corelyrics.Result) *LyricsPayload {
	if r == nil {
		return &LyricsPayload{Synced: []LyricLine{}}
	}
	synced := make([]LyricLine, 0, len(r.Synced))
	for _, l := range r.Synced {
		words := make([]LyricWord, 0, len(l.Words))
		for _, w := range l.Words {
			words = append(words, LyricWord{Start: float64(w.Start), End: float64(w.End), Text: w.Text})
		}
		synced = append(synced, LyricLine{
			Start:      float64(l.Start),
			End:        float64(l.End),
			Text:       l.Text,
			Words:      words,
			Voice:      string(l.Voice),
			Background: l.Background,
			Group:      l.Group,
		})
	}
	var voices map[string]corelyrics.Voice
	if len(r.Voices) > 0 {
		voices = make(map[string]corelyrics.Voice, len(r.Voices))
		for id, v := range r.Voices {
			voices[string(id)] = v
		}
	}
	return &LyricsPayload{
		Found:        r.Found,
		Source:       string(r.Source),
		Cached:       r.Cached,
		Attribution:  r.Attribution,
		Synced:       synced,
		Plain:        r.Plain,
		Instrumental: r.Instrumental,
		Voices:       voices,
	}
}

func handleGet(conn *ipc.ConnWriter, req ipc.Request, mgr *Manager) {
	r := parseRequest(req.Params)
	override := mgr.getOverride(r.core)
	useDux := r.isDuxMusicPlayer && r.preferDuxMusic && mgr.duxMusic != nil && mgr.duxMusic.IsConnected()
	if useDux && (override == "" || override == "dux-music") {
		if duxRes, ok := mgr.duxMusic.CurrentResult(r.core.Title); ok {
			conn.Respond(req.ID, duxRes)
			return
		}
		if mgr.duxMusic.IsLoading() {
			conn.Respond(req.ID, &LyricsPayload{
				DuxMusicConnected: true,
				DuxMusicPending:   true,
				Source:            "dux-music",
				Synced:            []LyricLine{},
			})
			return
		}
		conn.Respond(req.ID, &LyricsPayload{
			DuxMusicConnected: true,
			Source:            "dux-music",
			Synced:            []LyricLine{},
		})
		return
	}

	result, err := mgr.client.Lookup(context.Background(), r.core)
	if err != nil {
		conn.RespondError(req.ID, err.Error())
		return
	}

	conn.Respond(req.ID, convertCoreResult(result))
	mgr.client.Prune()
}

type choicesResult struct {
	Chosen  corelyrics.Provider `json:"chosen"`
	Choices []corelyrics.Choice `json:"choices"`
}

func handleChoices(conn *ipc.ConnWriter, req ipc.Request, mgr *Manager) {
	r := parseRequest(req.Params)
	choices, err := mgr.client.Choices(context.Background(), r.core)
	if err != nil {
		conn.RespondError(req.ID, err.Error())
		return
	}
	chosen := mgr.client.Chosen(r.core)
	if ov := mgr.getOverride(r.core); ov == "dux-music" {
		chosen = "dux-music"
	}
	if r.isDuxMusicPlayer && r.preferDuxMusic && mgr.duxMusic != nil && mgr.duxMusic.IsConnected() {
		if duxRes, ok := mgr.duxMusic.CurrentResult(r.core.Title); ok && duxRes.Found {
			syncKind := corelyrics.SyncNone
			for _, l := range duxRes.Synced {
				if len(l.Words) > 0 || len(l.Readings) > 0 {
					syncKind = corelyrics.SyncWord
					break
				}
				syncKind = corelyrics.SyncLine
			}
			duxChoice := corelyrics.Choice{
				Source:       "dux-music",
				Attribution:  corelyrics.Attribution{Name: "Dux Music"},
				Sync:         syncKind,
				Instrumental: duxRes.Instrumental,
			}
			choices = append([]corelyrics.Choice{duxChoice}, choices...)
		}
	}
	conn.Respond(req.ID, choicesResult{Chosen: chosen, Choices: choices})
}

func handleChoose(conn *ipc.ConnWriter, req ipc.Request, mgr *Manager) {
	r := parseRequest(req.Params)
	source := params.StringOpt(req.Params, "source", "")
	if source == "dux-music" || source == "" {
		mgr.setOverride(r.core, source)
	} else {
		mgr.setOverride(r.core, "")
	}
	if source == "dux-music" {
		conn.Respond(req.ID, models.SuccessResult{Success: true})
		return
	}
	if err := mgr.client.Choose(r.core, corelyrics.Provider(source)); err != nil {
		conn.RespondError(req.ID, err.Error())
		return
	}
	conn.Respond(req.ID, models.SuccessResult{Success: true})
}
