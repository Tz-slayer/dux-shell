package lyrics

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"io"
	"net/http"
	"strings"
	"testing"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func TestParseQRCProducesWordTimedLines(t *testing.T) {
	got, err := parseQRC(`<QrcInfos><LyricInfo><Lyric_1 LyricType="1" LyricContent="[ti:Title]&#10;[1000,900]hello (1000,400)world(1400,500)"/></LyricInfo></QrcInfos>`)
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 1 {
		t.Fatalf("got %d lines, want 1", len(got.Synced))
	}
	line := got.Synced[0]
	if line.Start != 1 || line.End != 1.9 || line.Text != "hello world" || len(line.Words) != 2 {
		t.Fatalf("unexpected QRC line: %+v", line)
	}
	if line.Words[0].Text != "hello " || line.Words[0].Start != 1 || line.Words[0].End != 1.4 {
		t.Fatalf("unexpected first QRC word: %+v", line.Words[0])
	}
}

func TestParseQRCHandlesLineOnlyAndDropsEmptyCueLines(t *testing.T) {
	got, err := parseQRC(`<Lyric_1 LyricType="1" LyricContent="[1000,500]line only&#10;[2000,300](2000,300)"/>`)
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 1 || got.Synced[0].Text != "line only" || len(got.Synced[0].Words) != 0 {
		t.Fatalf("unexpected QRC fallback rows: %+v", got.Synced)
	}
}

func TestParseQRCRejectsLyricsContainingOnlyEmptyCueRows(t *testing.T) {
	if _, err := parseQRC(`<Lyric_1 LyricType="1" LyricContent="[2000,300](2000,300)"/>`); err == nil {
		t.Fatal("QRC containing only empty cue rows unexpectedly parsed")
	}
}

func TestParseQQProviderLyricsCombinesQRCTranslationAndRomanization(t *testing.T) {
	got, err := parseQQLyrics(qqLyricsResponse{
		Lyric: `<Lyric_1 LyricType="1" LyricContent="[1000,600]hello (1000,300)world(1300,300)"/>`,
		Trans: `<Lyric_1 LyricType="1" LyricContent="[1000,600]你好(1000,600)"/>`,
		Roma:  `<Lyric_1 LyricType="1" LyricContent="[1000,600]ni hao(1000,600)"/>`,
	})
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 3 || got.Synced[0].Text != "hello world" || len(got.Synced[0].Words) != 2 {
		t.Fatalf("QQ QRC was not selected as the timed original track: %+v", got.Synced)
	}
	if got.Synced[1].Voice != pronunciationVoice || got.Synced[2].Voice != translationVoice {
		t.Fatalf("QQ secondary tracks were not composed: %+v", got.Synced)
	}
}

func TestParseQQTrackAcceptsBase64EncodedQRC(t *testing.T) {
	const qrc = `<Lyric_1 LyricType="1" LyricContent="[1000,600]hello(1000,600)"/>`
	encoded := base64.StdEncoding.EncodeToString([]byte(qrc))

	got, err := parseQQTrack(encoded)
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 1 || got.Synced[0].Text != "hello" || len(got.Synced[0].Words) != 1 {
		t.Fatalf("Base64 QRC was not decoded with word timing: %+v", got.Synced)
	}
}

func TestParseQQTrackKeepsLineSyncedLRCWithoutCipherAttempt(t *testing.T) {
	got, err := parseQQTrack("[00:01.000]first line\n[00:02.000]second line")
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 2 || got.Synced[0].Text != "first line" || len(got.Synced[0].Words) != 0 {
		t.Fatalf("unexpected line-synced QQ fallback: %+v", got.Synced)
	}
}

func TestQQLegacyLyricsKeepWordTimingAndRomanization(t *testing.T) {
	encode := func(value string) string { return base64.StdEncoding.EncodeToString([]byte(value)) }
	const primary = `<Lyric_1 LyricType="1" LyricContent="[1000,600]hello(1000,600)"/>`
	const romanization = `<Lyric_1 LyricType="1" LyricContent="[1000,600]he-lo(1000,600)"/>`
	provider := &nativeProvider{http: &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		return jsonResponse(`{"lyric":"` + encode(primary) + `","trans":"","roma":"` + encode(romanization) + `"}`), nil
	})}}

	got, err := provider.fetchQQLegacyLyrics(context.Background(), &qqSong{Songmid: "test"})
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 2 || len(got.Synced[0].Words) != 1 || got.Synced[1].Voice != pronunciationVoice {
		t.Fatalf("legacy QQ lyrics lost QRC cues or romanization: %+v", got.Synced)
	}
}

func TestQQFetchRequestsQRCTranslationAndRomanization(t *testing.T) {
	var requested map[string]any
	provider := &nativeProvider{http: &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		if request.Method == http.MethodGet {
			body := `{"data":{"song":{"list":[{"songid":123,"songmid":"mid","songname":"title","interval":2,"singer":[{"name":"artist"}]}]}}}`
			return jsonResponse(body), nil
		}
		var envelope map[string]any
		if err := json.NewDecoder(request.Body).Decode(&envelope); err != nil {
			return nil, err
		}
		requestData := envelope["request"].(map[string]any)
		if requestData["method"] == "GetSession" {
			body := `{"code":0,"request":{"code":0,"data":{"session":{"uid":"1","sid":"s","userip":"127.0.0.1"}}}}`
			return jsonResponse(body), nil
		}
		requested = requestData["param"].(map[string]any)
		body := `{"code":0,"request":{"code":0,"data":{"lyric":"<Lyric_1 LyricType=\"1\" LyricContent=\"[1000,600]word(1000,600)\"/>","trans":"","roma":""}}}`
		return jsonResponse(body), nil
	})}}

	lyrics, err := provider.fetchQQ(context.Background(), corelyrics.Request{Title: "title", Artist: "artist", Album: "album", Duration: 2_000_000_000})
	if err != nil {
		t.Fatal(err)
	}
	if requested == nil || requested["qrc"] != float64(1) || requested["trans"] != float64(1) || requested["roma"] != float64(1) {
		t.Fatalf("QQ request did not ask for QRC + translation + romanization: %#v", requested)
	}
	if len(lyrics.Synced) != 1 || len(lyrics.Synced[0].Words) != 1 {
		t.Fatalf("QQ response did not preserve word timing: %+v", lyrics.Synced)
	}
}

func TestDecodeQRCRejectsMalformedCiphertext(t *testing.T) {
	if _, err := decryptQRC("not-hex"); err == nil {
		t.Fatal("malformed QRC ciphertext unexpectedly decoded")
	}
}

func TestQQSessionAcceptsNumericUID(t *testing.T) {
	var response qqSessionResponse
	if err := json.Unmarshal([]byte(`{"session":{"uid":6815381194,"sid":"session","userip":"127.0.0.1"}}`), &response); err != nil {
		t.Fatal(err)
	}
	if response.Session.UID != "6815381194" {
		t.Fatalf("QQ session UID = %q", response.Session.UID)
	}
}

func jsonResponse(body string) *http.Response {
	return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(body)), Header: make(http.Header)}
}
