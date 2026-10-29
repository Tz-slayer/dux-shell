package lyrics

import (
	"context"
	"net/http"
	"net/url"
	"strconv"
	"strings"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

const (
	neteaseSearchURL = "https://music.163.com/api/search/get/web"
	neteaseLyricsURL = "https://music.163.com/api/song/lyric"
)

func (p *nativeProvider) fetchNetEase(ctx context.Context, req corelyrics.Request) (*corelyrics.Lyrics, error) {
	queries := nativeSearchQueries(req)
	var candidate *neteaseSong
	searchSucceeded := false
	var lastSearchError error
	fields := func(song neteaseSong) (string, []string, string, int64, bool) {
		artists := make([]string, 0, len(song.Artists))
		for _, artist := range song.Artists {
			artists = append(artists, artist.Name)
		}
		return song.Name, artists, song.Album.Name, song.Duration, song.ID > 0
	}
	for queryIndex, query := range queries {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		if query == "" {
			continue
		}
		response, err := p.netEaseSearch(ctx, query)
		if err != nil {
			lastSearchError = err
			continue
		}
		searchSucceeded = true
		queryCandidate := chooseNetEaseSong(req, response.Result.Songs)
		candidate = preferNativeSong(req, candidate, queryCandidate, fields)
		if nativeSongIsStrong(req, candidate, fields, queryIndex) {
			break
		}
	}
	if candidate == nil {
		if !searchSucceeded && lastSearchError != nil {
			return nil, lastSearchError
		}
		return nil, errNativeNotFound
	}

	var response neteaseLyricsResponse
	if err := p.getJSON(ctx, neteaseLyricsURL, url.Values{
		"id": {strconv.FormatInt(candidate.ID, 10)},
		"lv": {"1"},
		"kv": {"1"},
		"tv": {"-1"},
		"rv": {"-1"},
		"yv": {"-1"},
	}, &response); err != nil {
		return nil, err
	}
	return parseNetEaseLyrics(response)
}

func (p *nativeProvider) netEaseSearch(ctx context.Context, query string) (neteaseSearchResponse, error) {
	values := url.Values{"s": {query}, "type": {"1"}, "offset": {"0"}, "limit": {"20"}}
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, neteaseSearchURL, strings.NewReader(values.Encode()))
	if err != nil {
		return neteaseSearchResponse{}, err
	}
	request.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	request.Header.Set("Referer", "https://music.163.com/")
	request.Header.Set("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36")
	var response neteaseSearchResponse
	if err := p.doJSON(request, &response); err != nil {
		return neteaseSearchResponse{}, err
	}
	return response, nil
}

func parseNetEaseLyrics(response neteaseLyricsResponse) (*corelyrics.Lyrics, error) {
	var parsed *corelyrics.Lyrics
	var err error
	if yrc := strings.TrimSpace(fieldText(response.YRC)); yrc != "" {
		parsed, err = parseYRC(yrc)
	}
	if parsed == nil || err != nil {
		return parseProviderLyrics(fieldText(response.LRC), fieldText(response.Translation), fieldText(response.Pronunciation))
	}
	attachProviderTrack(parsed, fieldText(response.Translation), translationVoice)
	attachProviderTrack(parsed, fieldText(response.Pronunciation), pronunciationVoice)
	return parsed, nil
}

type neteaseSearchResponse struct {
	Result struct {
		Songs []neteaseSong `json:"songs"`
	} `json:"result"`
}

type neteaseSong struct {
	ID       int64           `json:"id"`
	Duration int64           `json:"duration"`
	Name     string          `json:"name"`
	Artists  []neteaseArtist `json:"artists"`
	Album    neteaseAlbum    `json:"album"`
}

type neteaseArtist struct {
	Name string `json:"name"`
}

type neteaseAlbum struct {
	Name string `json:"name"`
}

type neteaseLyricsResponse struct {
	LRC           lyricField `json:"lrc"`
	YRC           lyricField `json:"yrc"`
	Translation   lyricField `json:"tlyric"`
	Pronunciation lyricField `json:"romalrc"`
}

func chooseNetEaseSong(req corelyrics.Request, songs []neteaseSong) *neteaseSong {
	return chooseNativeSong(req, songs, func(song neteaseSong) (string, []string, string, int64, bool) {
		artists := make([]string, 0, len(song.Artists))
		for _, artist := range song.Artists {
			artists = append(artists, artist.Name)
		}
		return song.Name, artists, song.Album.Name, song.Duration, song.ID > 0
	})
}
