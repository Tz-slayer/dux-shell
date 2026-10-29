package lyrics

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"strings"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/duxlabs-dev/dux-shell/core/internal/server/lyrics/qrcdecode"
)

const (
	qqSearchURL         = "https://shc.y.qq.com/soso/fcgi-bin/client_search_cp"
	qqSearchFallbackURL = "https://c.y.qq.com/soso/fcgi-bin/client_search_cp"
	qqLyricsURL         = "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg"
	qqRPCURL            = "https://u.y.qq.com/cgi-bin/musicu.fcg"
)

func (p *nativeProvider) fetchQQ(ctx context.Context, req corelyrics.Request) (*corelyrics.Lyrics, error) {
	var payload qqSearchResponse
	queries := nativeSearchQueries(req)
	var candidate *qqSong
	searchSucceeded := false
	var lastSearchError error
	fields := func(song qqSong) (string, []string, string, int64, bool) {
		artists := make([]string, 0, len(song.Singer))
		for _, artist := range song.Singer {
			artists = append(artists, artist.Name)
		}
		return song.Songname, artists, song.Album, int64(song.Interval) * 1000, song.Songmid != ""
	}
	for queryIndex, query := range queries {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		if query == "" {
			continue
		}
		var err error
		payload, err = p.qqSearch(ctx, query)
		if err != nil {
			lastSearchError = err
			continue
		}
		searchSucceeded = true
		queryCandidate := chooseQQSong(req, payload.Data.Song.List)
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

	if candidate.SongID > 0 {
		lyrics, err := p.qqRPCFetchLyrics(ctx, req, candidate)
		if err == nil {
			return lyrics, nil
		}
	}

	return p.fetchQQLegacyLyrics(ctx, candidate)
}

func (p *nativeProvider) fetchQQLegacyLyrics(ctx context.Context, candidate *qqSong) (*corelyrics.Lyrics, error) {

	var response qqLyricsResponse
	if err := p.getJSON(ctx, qqLyricsURL, url.Values{
		"songmid":  {candidate.Songmid},
		"g_tk":     {"5381"},
		"format":   {"json"},
		"nobase64": {"1"},
	}, &response); err != nil {
		return nil, err
	}
	return parseQQLyrics(response)
}

func (p *nativeProvider) qqSearch(ctx context.Context, query string) (qqSearchResponse, error) {
	values := url.Values{"w": {query}, "format": {"json"}, "n": {"10"}}
	var lastErr error
	for _, endpoint := range []string{qqSearchURL, qqSearchFallbackURL} {
		var response qqSearchResponse
		if err := p.getJSON(ctx, endpoint, values, &response); err == nil {
			return response, nil
		} else {
			lastErr = err
		}
	}
	return qqSearchResponse{}, lastErr
}

type qqSearchResponse struct {
	Data struct {
		Song struct {
			List []qqSong `json:"list"`
		} `json:"song"`
	} `json:"data"`
}

type qqSong struct {
	SongID   int64      `json:"songid"`
	Songmid  string     `json:"songmid"`
	Songname string     `json:"songname"`
	Album    string     `json:"albumname"`
	Interval int        `json:"interval"`
	Singer   []qqSinger `json:"singer"`
}

type qqSinger struct {
	Name string `json:"name"`
}

type qqLyricsResponse struct {
	Lyric string `json:"lyric"`
	Trans string `json:"trans"`
	Roma  string `json:"roma"`
}

func chooseQQSong(req corelyrics.Request, songs []qqSong) *qqSong {
	return chooseNativeSong(req, songs, func(song qqSong) (string, []string, string, int64, bool) {
		artists := make([]string, 0, len(song.Singer))
		for _, artist := range song.Singer {
			artists = append(artists, artist.Name)
		}
		return song.Songname, artists, song.Album, int64(song.Interval) * 1000, song.Songmid != ""
	})
}

func (p *nativeProvider) qqRPCFetchLyrics(ctx context.Context, req corelyrics.Request, song *qqSong) (*corelyrics.Lyrics, error) {
	session, err := p.qqSession(ctx)
	if err != nil {
		return nil, err
	}
	param := map[string]any{
		"albumName":  base64.StdEncoding.EncodeToString([]byte(req.Album)),
		"crypt":      1,
		"ct":         19,
		"cv":         2111,
		"interval":   req.Duration.Milliseconds() / 1000,
		"lrc_t":      0,
		"qrc":        1,
		"qrc_t":      0,
		"roma":       1,
		"roma_t":     0,
		"singerName": base64.StdEncoding.EncodeToString([]byte(req.Artist)),
		"songID":     song.SongID,
		"songName":   base64.StdEncoding.EncodeToString([]byte(req.Title)),
		"trans":      1,
		"trans_t":    0,
		"type":       0,
	}
	var response qqLyricsResponse
	if err := p.qqRPC(ctx, session, "GetPlayLyricInfo", "music.musichallSong.PlayLyricInfo", param, &response); err != nil {
		return nil, err
	}
	return parseQQLyrics(response)
}

func parseQQLyrics(response qqLyricsResponse) (*corelyrics.Lyrics, error) {
	primary, err := parseQQTrack(response.Lyric)
	if err != nil {
		return parseProviderLyrics(response.Lyric, response.Trans, response.Roma)
	}
	attachQQTrack(primary, response.Trans, translationVoice)
	attachQQTrack(primary, response.Roma, pronunciationVoice)
	return primary, nil
}

func parseQQTrack(source string) (*corelyrics.Lyrics, error) {
	source = strings.TrimSpace(source)
	if source == "" || len(source) > maxQRCBytes*3 {
		return nil, errNativeNotFound
	}
	if lyrics, err := parseQRC(source); err == nil {
		return lyrics, nil
	}
	if lyrics, err := parseTimedLRC(source); err == nil {
		return lyrics, nil
	}

	if decoded, err := decodeQQLyricsBase64(source); err == nil {
		if lyrics, err := parseQRC(string(decoded)); err == nil {
			return lyrics, nil
		}
		if lyrics, err := parseTimedLRC(string(decoded)); err == nil {
			return lyrics, nil
		}
		if lyrics, err := parseDecryptedQRC(decoded); err == nil {
			return lyrics, nil
		}
	}
	if decrypted, err := decryptQRC(source); err == nil {
		if lyrics, parseErr := parseQRC(decrypted); parseErr == nil {
			return lyrics, nil
		}
	}
	return nil, errNativeNotFound
}

func parseTimedLRC(source string) (*corelyrics.Lyrics, error) {
	lyrics, err := corelyrics.ParseLRC([]byte(source))
	if err != nil || len(lyrics.Synced) == 0 {
		return nil, errNativeNotFound
	}
	return lyrics, nil
}

func decodeQQLyricsBase64(source string) ([]byte, error) {
	encodings := []*base64.Encoding{
		base64.StdEncoding,
		base64.RawStdEncoding,
		base64.URLEncoding,
		base64.RawURLEncoding,
	}
	for _, encoding := range encodings {
		decoded, err := encoding.DecodeString(source)
		if err == nil && len(decoded) > 0 && len(decoded) <= maxQRCBytes*2 {
			return decoded, nil
		}
	}
	return nil, fmt.Errorf("invalid Base64 QQ lyrics payload")
}

func parseDecryptedQRC(payload []byte) (*corelyrics.Lyrics, error) {
	if len(payload) == 0 {
		return nil, errNativeNotFound
	}
	if lyrics, err := decryptQRC(string(payload)); err == nil {
		if parsed, parseErr := parseQRC(lyrics); parseErr == nil {
			return parsed, nil
		}
	}
	if len(payload)%8 != 0 || isASCII(string(payload)) {
		return nil, errNativeNotFound
	}
	decrypted, err := qrcdecode.DecodeQRC(payload)
	if err != nil {
		return nil, err
	}
	return parseQRC(string(decrypted))
}

func attachQQTrack(primary *corelyrics.Lyrics, source string, voice corelyrics.VoiceID) {
	if strings.TrimSpace(source) == "" {
		return
	}
	secondary, err := parseQQTrack(source)
	if err == nil {
		attachSecondaryLines(primary, secondary, voice)
	}
}

func qqRPCPayload(method, module string, comm map[string]any, param map[string]any) map[string]any {
	return map[string]any{
		"comm": comm,
		"request": map[string]any{
			"method": method,
			"module": module,
			"param":  param,
		},
	}
}

func qqSessionComm(session qqSession) map[string]any {
	return map[string]any{
		"ct": 11, "cv": "1003006", "v": "1003006", "os_ver": "15",
		"phonetype": "24122RKC7C", "rom": "Android 15", "tmeAppID": "qqmusiclight",
		"nettype": "NETWORK_WIFI", "udid": "0", "uid": session.UID, "sid": session.SID, "userip": session.UserIP,
	}
}

func (p *nativeProvider) qqSession(ctx context.Context) (qqSession, error) {
	p.qqSessionMu.Lock()
	if p.qqSessionData.UID != "" {
		session := p.qqSessionData
		p.qqSessionMu.Unlock()
		return session, nil
	}
	p.qqSessionMu.Unlock()

	var response qqSessionResponse
	if err := p.qqRPC(ctx, qqSession{}, "GetSession", "music.getSession.session", map[string]any{"caller": 0, "uid": "0", "vkey": 0}, &response); err != nil {
		return qqSession{}, err
	}
	session := response.Session
	if session.UID == "" || session.SID == "" {
		return qqSession{}, fmt.Errorf("QQ Music returned an incomplete lyric session")
	}
	p.qqSessionMu.Lock()
	if p.qqSessionData.UID == "" {
		p.qqSessionData = session
	} else {
		session = p.qqSessionData
	}
	p.qqSessionMu.Unlock()
	return session, nil
}

func (p *nativeProvider) qqRPC(ctx context.Context, session qqSession, method, module string, param map[string]any, target any) error {
	body, err := json.Marshal(qqRPCPayload(method, module, qqSessionComm(session), param))
	if err != nil {
		return err
	}
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, qqRPCURL, strings.NewReader(string(body)))
	if err != nil {
		return err
	}
	request.Header.Set("Content-Type", "application/json")
	request.Header.Set("User-Agent", "okhttp/3.14.9")
	var envelope qqRPCEnvelope
	if err := p.doJSON(request, &envelope); err != nil {
		return err
	}
	if envelope.Code != 0 || envelope.Request.Code != 0 {
		return fmt.Errorf("QQ Music lyric API returned code %s", strconv.FormatInt(firstNonZero(envelope.Request.Code, envelope.Code), 10))
	}
	if err := json.Unmarshal(envelope.Request.Data, target); err != nil {
		return fmt.Errorf("decode QQ Music lyric payload: %w", err)
	}
	return nil
}

func firstNonZero(values ...int64) int64 {
	for _, value := range values {
		if value != 0 {
			return value
		}
	}
	return 0
}

type qqSession struct {
	UID    string `json:"uid"`
	SID    string `json:"sid"`
	UserIP string `json:"userip"`
}

func (session *qqSession) UnmarshalJSON(data []byte) error {
	var values struct {
		UID    json.RawMessage `json:"uid"`
		SID    string          `json:"sid"`
		UserIP string          `json:"userip"`
	}
	if err := json.Unmarshal(data, &values); err != nil {
		return err
	}
	if len(values.UID) > 0 && string(values.UID) != "null" {
		if err := json.Unmarshal(values.UID, &session.UID); err != nil {
			var numeric json.Number
			if numberErr := json.Unmarshal(values.UID, &numeric); numberErr != nil {
				return fmt.Errorf("decode QQ session uid: %w", err)
			}
			session.UID = numeric.String()
		}
	}
	session.SID = values.SID
	session.UserIP = values.UserIP
	return nil
}

type qqSessionResponse struct {
	Session qqSession `json:"session"`
}

type qqRPCEnvelope struct {
	Code    int64 `json:"code"`
	Request struct {
		Code int64           `json:"code"`
		Data json.RawMessage `json:"data"`
	} `json:"request"`
}
