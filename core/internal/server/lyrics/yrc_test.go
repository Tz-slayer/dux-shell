package lyrics

import (
	"context"
	"io"
	"net/http"
	"strings"
	"testing"
	"time"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func TestParseYRCProducesWordTimedLines(t *testing.T) {
	got, err := parseYRC("[26490,1000](26490,450,0)愛(26940,190,0)の (27130,240,0)イ(27370,120,0)ロハ")
	if err != nil {
		t.Fatal(err)
	}
	if len(got.Synced) != 1 {
		t.Fatalf("got %d lines, want 1", len(got.Synced))
	}
	line := got.Synced[0]
	if line.Start != 26.49 || line.End != 27.49 || line.Text != "愛の イロハ" {
		t.Fatalf("unexpected line: %+v", line)
	}
	if len(line.Words) != 4 {
		t.Fatalf("got %d timed words, want 4", len(line.Words))
	}
	if line.Words[1].Start != 26.94 || line.Words[1].End != 27.13 || line.Words[1].Text != "の " {
		t.Fatalf("unexpected second cue: %+v", line.Words[1])
	}
	var reconstructed string
	for _, word := range line.Words {
		reconstructed += word.Text
	}
	if reconstructed != line.Text {
		t.Fatalf("word text %q does not reconstruct line %q", reconstructed, line.Text)
	}
}

func TestParseYRCKeepsTextBeforeFirstCue(t *testing.T) {
	got, err := parseYRC("[1000,900]  (1000,450,0)word(1450,450,0)timed")
	if err != nil {
		t.Fatal(err)
	}
	line := got.Synced[0]
	if line.Text != "  wordtimed" || len(line.Words) != 2 || line.Words[0].Text != "  word" {
		t.Fatalf("prefix text was not preserved: %+v", line)
	}
}

func TestParseNetEasePrefersYRCAndKeepsTranslationAndRomanization(t *testing.T) {
	lyrics, err := parseNetEaseLyrics(neteaseLyricsResponse{
		LRC:           lyricField{Lyric: "[00:01.00]line-only"},
		YRC:           lyricField{Lyric: "[1000,900](1000,450,0)原文(1450,450,0)歌词"},
		Translation:   lyricField{Lyric: "[00:01.00]translation"},
		Pronunciation: lyricField{Lyric: "[00:01.00]romanization"},
	})
	if err != nil {
		t.Fatal(err)
	}
	if len(lyrics.Synced) != 3 {
		t.Fatalf("got %d timeline rows, want original plus translation and romanization", len(lyrics.Synced))
	}
	if lyrics.Synced[0].Text != "原文歌词" || len(lyrics.Synced[0].Words) != 2 {
		t.Fatalf("YRC was not selected as the original track: %+v", lyrics.Synced[0])
	}
	if lyrics.Synced[1].Voice != pronunciationVoice || lyrics.Synced[2].Voice != translationVoice {
		t.Fatalf("secondary tracks were not retained: %+v", lyrics.Synced)
	}
}

func TestParseNetEaseFallsBackToLRCWhenYRCIsInvalid(t *testing.T) {
	lyrics, err := parseNetEaseLyrics(neteaseLyricsResponse{
		LRC: lyricField{Lyric: "[00:01.00]line-only"},
		YRC: lyricField{Lyric: "not a YRC"},
	})
	if err != nil {
		t.Fatal(err)
	}
	if len(lyrics.Synced) != 1 || lyrics.Synced[0].Text != "line-only" || len(lyrics.Synced[0].Words) != 0 {
		t.Fatalf("unexpected LRC fallback result: %+v", lyrics.Synced)
	}
}

func TestNetEaseFetchRequestsWordTimedLyrics(t *testing.T) {
	var requestedYRC string
	provider := &nativeProvider{http: &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		body := `{"result":{"songs":[{"id":123,"duration":2000,"name":"title","artists":[{"name":"artist"}]}]}}`
		if request.URL.Path == "/api/song/lyric" {
			requestedYRC = request.URL.Query().Get("yv")
			body = `{"lrc":{"lyric":"[00:01.00]line only"},"yrc":{"lyric":"[1000,900](1000,450,0)word(1450,450,0)timed"},"tlyric":{"lyric":"[00:01.00]translation"}}`
		}
		return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(body)), Header: make(http.Header)}, nil
	})}}

	lyrics, err := provider.fetchNetEase(context.Background(), corelyrics.Request{Title: "title", Artist: "artist", Duration: 2_000_000_000})
	if err != nil {
		t.Fatal(err)
	}
	if requestedYRC != "-1" {
		t.Fatalf("requested yv=%q, want -1 to request any available YRC", requestedYRC)
	}
	if len(lyrics.Synced) != 2 || len(lyrics.Synced[0].Words) != 2 || lyrics.Synced[0].Text != "wordtimed" {
		t.Fatalf("NetEase response did not retain YRC cues: %+v", lyrics.Synced)
	}
}

func TestNetEaseFetchFindsWordTimedTrackWithFullMetadataSearch(t *testing.T) {
	var searchQueries []string
	var lyricSongID string
	provider := &nativeProvider{http: &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		body := `{}`
		if request.URL.Path == "/api/search/get/web" {
			_ = request.ParseForm()
			query := request.Form.Get("s")
			searchQueries = append(searchQueries, query)
			switch query {
			case "稻香 周杰倫 魔杰座", "稻香 周杰倫":
				body = `{"result":{"songs":[{"id":100,"duration":223453,"name":"稻香","artists":[{"name":"王菲"}],"album":{"name":"other album"}}]}}`
			case "稻香 魔杰座":
				body = `{"result":{"songs":[{"id":185709,"duration":223453,"name":"稻香","artists":[{"name":"周杰伦"}],"album":{"name":"魔杰座"}}]}}`
			}
		} else {
			lyricSongID = request.URL.Query().Get("id")
			body = `{"yrc":{"lyric":"[1000,900](1000,450,0)稻香(1450,450,0)"}}`
		}
		return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(body)), Header: make(http.Header)}, nil
	})}}

	lyrics, err := provider.fetchNetEase(context.Background(), corelyrics.Request{
		Title: "稻香", Artist: "周杰倫", Album: "魔杰座", Duration: 223453 * time.Millisecond,
	})
	if err != nil {
		t.Fatal(err)
	}
	if strings.Join(searchQueries, "|") != "稻香 周杰倫 魔杰座|稻香 周杰倫|稻香 魔杰座|稻香" || lyricSongID != "185709" {
		t.Fatalf("search queries/id = %#v/%q, want stronger album match and exact Netease song 185709", searchQueries, lyricSongID)
	}
	if len(lyrics.Synced) != 1 || len(lyrics.Synced[0].Words) != 2 {
		t.Fatalf("word-timed YRC was not retained: %+v", lyrics.Synced)
	}
}

func TestParseYRCEmptyAndMalformedInput(t *testing.T) {
	if _, err := parseYRC(""); err == nil {
		t.Fatal("empty YRC unexpectedly parsed")
	}
	if _, err := parseYRC("[x,100](0,100,0)text"); err == nil {
		t.Fatal("malformed YRC unexpectedly parsed")
	}
	if _, err := parseYRC("[0,100]text"); err == nil {
		t.Fatal("line without word cues unexpectedly parsed as YRC")
	}
}

type roundTripFunc func(*http.Request) (*http.Response, error)

func (roundTrip roundTripFunc) RoundTrip(request *http.Request) (*http.Response, error) {
	return roundTrip(request)
}
