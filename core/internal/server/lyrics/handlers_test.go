package lyrics

import (
	"bufio"
	"context"
	"encoding/json"
	"net"
	"testing"

	"github.com/duxlabs-dev/dux-go/ipc"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func TestRequestFromExpandsLegacyLyricFlowAndDefaultsToNativeSources(t *testing.T) {
	request := requestFrom(ipc.Request{Params: map[string]any{
		"title": "title", "artist": "artist", "duration": 42,
		"providers": []any{"plugin_lyricflow", "qq", "netease"},
	}})
	if request.Title != "title" || request.Artist != "artist" || request.Duration.Seconds() != 42 {
		t.Fatalf("request fields were not parsed: %+v", request)
	}
	if len(request.Providers) != 4 || request.Providers[0] != qqProvider || request.Providers[1] != neteaseProvider {
		t.Fatalf("legacy provider alias was not expanded: %+v", request.Providers)
	}
	defaults := requestFrom(ipc.Request{}).Providers
	if len(defaults) == 0 || defaults[0] != qqProvider || defaults[1] != neteaseProvider {
		t.Fatalf("native lyric sources are not first in defaults: %+v", defaults)
	}
}

func TestNativeSourceResolutionAndProviderHelpers(t *testing.T) {
	if _, ok := resolveSource(qqProvider); !ok {
		t.Fatal("QQ native source did not resolve")
	}
	if _, ok := resolveSource("not-a-provider"); ok {
		t.Fatal("unknown provider unexpectedly resolved")
	}
	providers := []corelyrics.Provider{qqProvider, neteaseProvider}
	if providerIndex(providers, neteaseProvider) != 1 || providerIndex(providers, "missing") != -1 {
		t.Fatalf("provider index lookup failed")
	}
	if !hasProvider(providers, qqProvider) || hasProvider(providers, "missing") {
		t.Fatal("provider membership lookup failed")
	}
}

func TestLowPriorityFetcherPreservesResult(t *testing.T) {
	want := &corelyrics.Lyrics{Plain: "lyrics"}
	fetch := lowPriority(func(context.Context, corelyrics.Request) (*corelyrics.Lyrics, error) {
		return want, nil
	})
	got, err := fetch(context.Background(), corelyrics.Request{})
	if err != nil || got != want {
		t.Fatalf("low-priority fetch = (%v, %v), want (%v, nil)", got, err, want)
	}
}

func TestHandleRequestRespondsToUnknownMethod(t *testing.T) {
	serverConn, clientConn := net.Pipe()
	defer serverConn.Close()
	defer clientConn.Close()
	go HandleRequest(context.Background(), ipc.NewConnWriter(serverConn), ipc.Request{ID: 9, Method: "unknown"})
	var response ipc.Response[any]
	if err := json.NewDecoder(bufio.NewReader(clientConn)).Decode(&response); err != nil {
		t.Fatal(err)
	}
	if response.ID != 9 || response.Error != "unknown method: unknown" {
		t.Fatalf("unexpected error response: %+v", response)
	}
}

func TestHandleGetReturnsCacheOnlyResult(t *testing.T) {
	serverConn, clientConn := net.Pipe()
	defer serverConn.Close()
	defer clientConn.Close()
	request := ipc.Request{ID: 10, Method: "lyrics.get", Params: map[string]any{
		"title": "lyrics-handler-cache-only", "artist": "test", "providers": []any{"qq"},
	}}
	go handleGet(context.Background(), ipc.NewConnWriter(serverConn), request)
	var response ipc.Response[corelyrics.Result]
	if err := json.NewDecoder(bufio.NewReader(clientConn)).Decode(&response); err != nil {
		t.Fatal(err)
	}
	if response.Error != "" || response.Result == nil || response.Result.Found {
		t.Fatalf("unexpected cache-only IPC response: %+v", response)
	}
}

func TestLookupProvidersCacheOnlyNeverNeedsNetwork(t *testing.T) {
	for _, provider := range []corelyrics.Provider{qqProvider, corelyrics.BetterLyrics, corelyrics.KuGou} {
		result, err := lookupProviders(context.Background(), corelyrics.Request{
			Title: "cache only", Artist: "test", CacheOnly: true,
			Providers: []corelyrics.Provider{provider},
		})
		if err != nil || result == nil || result.Found {
			t.Fatalf("cache-only lookup for %q = (%+v, %v)", provider, result, err)
		}
	}
}

func TestPreferSecondaryResultOverWordSyncedLyrics(t *testing.T) {
	wordSynced := &corelyrics.Result{
		Found:  true,
		Source: corelyrics.BetterLyrics,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Text: "word-synced", Words: []corelyrics.Word{{Text: "word"}}}}},
	}
	translated := &corelyrics.Result{
		Found:  true,
		Source: neteaseProvider,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{
			{Text: "原文"},
			{Text: "翻译", Voice: translationVoice},
			{Text: "发音", Voice: pronunciationVoice},
		}},
	}

	got := selectLyricsResult([]*corelyrics.Result{wordSynced, translated})
	if got == nil || got.Source != neteaseProvider {
		t.Fatalf("selected %v, want source %q with translation and pronunciation", got, neteaseProvider)
	}
}

func TestSelectLyricsResultFallsBackWhenNoProviderHasSecondaryLyrics(t *testing.T) {
	result := &corelyrics.Result{
		Found:  true,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Text: "plain synced lyrics"}}},
	}

	if got := selectLyricsResult([]*corelyrics.Result{result}); got != result {
		t.Fatalf("fallback selected %v, want the original lyrics result", got)
	}
}

func TestSelectLyricsResultPrefersBothSecondaryTracks(t *testing.T) {
	translationOnly := &corelyrics.Result{
		Found: true,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{
			{Text: "原文"},
			{Text: "翻译", Voice: translationVoice},
		}},
	}
	complete := &corelyrics.Result{
		Found: true,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{
			{Text: "原文"},
			{Text: "翻译", Voice: translationVoice},
			{Text: "发音", Voice: pronunciationVoice},
		}},
	}

	if got := selectLyricsResult([]*corelyrics.Result{translationOnly, complete}); got != complete {
		t.Fatalf("selected %v, want source with both secondary tracks", got)
	}
}

func TestSelectLyricsResultAugmentsSecondaryLyricsWithMatchingWordTimings(t *testing.T) {
	translated := &corelyrics.Result{
		Found:  true,
		Source: neteaseProvider,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Start: 10.1, Text: "愛のイロハを 学んでも", Voice: ""}, {Start: 10.1, Text: "即使学会", Voice: translationVoice}}},
	}
	wordSynced := &corelyrics.Result{
		Found:  true,
		Source: corelyrics.KuGou,
		Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Start: 10.4, Text: "愛のイロハを", Words: []corelyrics.Word{{Start: 10.4, End: 10.7, Text: "愛の"}, {Start: 10.7, End: 11, Text: "イロハを"}}}, {Start: 11, Text: "学んでも", Words: []corelyrics.Word{{Start: 11, End: 12, Text: "学んでも"}}}}},
	}

	got := selectLyricsResult([]*corelyrics.Result{wordSynced, translated})
	if got == nil || got.Source != neteaseProvider {
		t.Fatalf("selected %v, want translated primary source", got)
	}
	if got.Synced[0].Text != "愛のイロハを 学んでも" || len(got.Synced[0].Words) != 3 {
		t.Fatalf("primary line was not augmented with word timings: %+v", got.Synced[0])
	}
	var reconstructed string
	for _, word := range got.Synced[0].Words {
		reconstructed += word.Text
	}
	if reconstructed != got.Synced[0].Text {
		t.Fatalf("word text %q does not reconstruct primary lyric %q", reconstructed, got.Synced[0].Text)
	}
	if got.Synced[1].Voice != translationVoice || len(got.Synced[1].Words) != 0 {
		t.Fatalf("secondary line was modified: %+v", got.Synced[1])
	}
	if len(translated.Synced[0].Words) != 0 {
		t.Fatal("selection mutated the cached primary result")
	}
}

func TestMergeWordTimingsRejectsTextOrTimestampMismatch(t *testing.T) {
	primary := &corelyrics.Result{Found: true, Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Start: 10, Text: "original line"}}}}
	wrongText := &corelyrics.Result{Found: true, Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Start: 10, Text: "different words", Words: []corelyrics.Word{{Start: 10, End: 11, Text: "different words"}}}}}}
	wrongTime := &corelyrics.Result{Found: true, Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Start: 20, Text: "original line", Words: []corelyrics.Word{{Start: 20, End: 21, Text: "original line"}}}}}}

	for name, supplemental := range map[string]*corelyrics.Result{"text mismatch": wrongText, "timestamp mismatch": wrongTime} {
		t.Run(name, func(t *testing.T) {
			got := mergeWordTimings(primary, supplemental)
			if len(got.Synced[0].Words) != 0 {
				t.Fatalf("unexpectedly merged mismatched cue: %+v", got.Synced[0].Words)
			}
		})
	}
}

func TestSelectLyricsResultUsesProviderOrderForEqualResults(t *testing.T) {
	first := &corelyrics.Result{Found: true, Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Text: "first"}}}}
	second := &corelyrics.Result{Found: true, Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{{Text: "second"}}}}

	if got := selectLyricsResult([]*corelyrics.Result{first, second}); got != first {
		t.Fatalf("selected %v, want first provider result on equal sync tier", got)
	}
}
