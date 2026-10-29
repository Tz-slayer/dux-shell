package lyrics

import (
	"bytes"
	"compress/zlib"
	"context"
	"encoding/base64"
	"errors"
	"html"
	"io"
	"net/http"
	"net/url"
	"sort"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

const (
	kugouSongsURL    = "https://mobileservice.kugou.com/api/v3/search/song"
	kugouSearchURL   = "https://lyrics.kugou.com/search"
	kugouDownloadURL = "https://lyrics.kugou.com/download"
)

var (
	errInvalidKugouKRC = errors.New("invalid KuGou KRC document")
	kugouKRCKey        = []byte{64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105}
)

type kugouSong struct {
	Name     string `json:"songname"`
	Singers  string `json:"singername"`
	Hash     string `json:"hash"`
	Duration int    `json:"duration"`
}

type kugouLyricCandidate struct {
	ID        string `json:"id"`
	AccessKey string `json:"accesskey"`
	Song      string `json:"song"`
	Singers   string `json:"singer"`
}

func (p *nativeProvider) fetchKuGou(ctx context.Context, req corelyrics.Request) (*corelyrics.Lyrics, error) {
	candidate, err := p.findKuGouCandidate(ctx, req)
	if err != nil {
		return nil, err
	}
	lyrics, err := p.downloadKuGou(ctx, candidate, "krc")
	if err == nil {
		if parsed, parseErr := decodeKuGouKRC(lyrics); parseErr == nil && len(parsed.Synced) > 0 {
			return parsed, nil
		}
	}

	lyrics, err = p.downloadKuGou(ctx, candidate, "lrc")
	if err != nil {
		return nil, err
	}
	return corelyrics.ParseLRC(lyrics)
}

func (p *nativeProvider) findKuGouCandidate(ctx context.Context, req corelyrics.Request) (kugouLyricCandidate, error) {
	keyword := strings.Join(nonEmptyStrings(req.Title, req.Artist), " ")
	query := url.Values{
		"version":  {"9108"},
		"plat":     {"0"},
		"pagesize": {"8"},
		"showtype": {"0"},
		"keyword":  {keyword},
	}
	var songs struct {
		Data struct {
			Info []kugouSong `json:"info"`
		} `json:"data"`
	}
	if err := p.getKuGouJSON(ctx, kugouSongsURL, query, &songs); err != nil {
		return kugouLyricCandidate{}, err
	}
	fields := func(song kugouSong) (string, []string, string, int64, bool) {
		return song.Name, strings.Split(song.Singers, "、"), "", int64(song.Duration) * 1000, song.Hash != ""
	}
	if song := chooseNativeSong(req, songs.Data.Info, fields); song != nil {
		candidate, err := p.searchKuGouLyrics(ctx, req, url.Values{"hash": {song.Hash}})
		if err == nil {
			return candidate, nil
		}
		if !errors.Is(err, errNativeNotFound) {
			return kugouLyricCandidate{}, err
		}
	}

	searchQuery := url.Values{"keyword": {keyword}}
	if seconds := req.Duration.Seconds(); seconds > 0 {
		searchQuery.Set("duration", strconv.Itoa(int(seconds*1000)))
	}
	return p.searchKuGouLyrics(ctx, req, searchQuery)
}

func (p *nativeProvider) searchKuGouLyrics(ctx context.Context, req corelyrics.Request, query url.Values) (kugouLyricCandidate, error) {
	query.Set("ver", "1")
	query.Set("man", "yes")
	query.Set("client", "pc")
	var response struct {
		Candidates []kugouLyricCandidate `json:"candidates"`
	}
	if err := p.getKuGouJSON(ctx, kugouSearchURL, query, &response); err != nil {
		return kugouLyricCandidate{}, err
	}
	fields := func(candidate kugouLyricCandidate) (string, []string, string, int64, bool) {
		return candidate.Song, strings.Split(candidate.Singers, "、"), "", 0, candidate.ID != "" && candidate.AccessKey != ""
	}
	if candidate := chooseNativeSong(req, response.Candidates, fields); candidate != nil {
		return *candidate, nil
	}
	return kugouLyricCandidate{}, errNativeNotFound
}

func (p *nativeProvider) downloadKuGou(ctx context.Context, candidate kugouLyricCandidate, format string) ([]byte, error) {
	query := url.Values{
		"ver":       {"1"},
		"client":    {"pc"},
		"charset":   {"utf8"},
		"fmt":       {format},
		"id":        {candidate.ID},
		"accesskey": {candidate.AccessKey},
	}
	var response struct {
		Content string `json:"content"`
	}
	if err := p.getKuGouJSON(ctx, kugouDownloadURL, query, &response); err != nil {
		return nil, err
	}
	data, err := base64.StdEncoding.DecodeString(response.Content)
	if err != nil {
		return nil, err
	}
	if len(data) > corelyrics.MaxSourceBytes {
		return nil, corelyrics.ErrTooLarge
	}
	return data, nil
}

func (p *nativeProvider) getKuGouJSON(ctx context.Context, endpoint string, query url.Values, target any) error {
	requestCtx, cancel := context.WithTimeout(ctx, 4*time.Second)
	defer cancel()
	request, err := http.NewRequestWithContext(requestCtx, http.MethodGet, endpoint+"?"+query.Encode(), nil)
	if err != nil {
		return err
	}
	request.Header.Set("Accept", "application/json")
	request.Header.Set("Referer", "https://www.kugou.com/")
	request.Header.Set("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36")
	return p.doJSON(request, target)
}

func decodeKuGouKRC(data []byte) (*corelyrics.Lyrics, error) {
	body, ok := bytes.CutPrefix(data, []byte("krc1"))
	if !ok {
		return nil, errInvalidKugouKRC
	}
	compressed := make([]byte, len(body))
	for index, value := range body {
		compressed[index] = value ^ kugouKRCKey[index%len(kugouKRCKey)]
	}
	reader, err := zlib.NewReader(bytes.NewReader(compressed))
	if err != nil {
		return nil, err
	}
	defer reader.Close()
	text, err := io.ReadAll(io.LimitReader(reader, corelyrics.MaxSourceBytes+1))
	if err != nil {
		return nil, err
	}
	if len(text) > corelyrics.MaxSourceBytes {
		return nil, corelyrics.ErrTooLarge
	}
	return parseKugouKRC(text)
}

func parseKugouKRC(data []byte) (*corelyrics.Lyrics, error) {
	if len(data) > corelyrics.MaxSourceBytes {
		return nil, corelyrics.ErrTooLarge
	}
	if !utf8.Valid(data) {
		return nil, corelyrics.ErrEncoding
	}
	lines := make([]corelyrics.Line, 0)
	wordCount := 0
	for _, raw := range strings.Split(string(data), "\n") {
		raw = strings.TrimSuffix(raw, "\r")
		if !strings.HasPrefix(raw, "[") {
			continue
		}
		stampEnd := strings.IndexByte(raw, ']')
		if stampEnd < 0 {
			continue
		}
		parts := strings.SplitN(raw[1:stampEnd], ",", 2)
		if len(parts) != 2 {
			continue
		}
		start, end, ok := kugouSpan(parts[0], parts[1])
		if !ok {
			continue
		}
		line := corelyrics.Line{Start: start, End: end}
		content := raw[stampEnd+1:]
		for len(content) > 0 {
			open := strings.IndexByte(content, '<')
			if open < 0 {
				break
			}
			content = content[open+1:]
			close := strings.IndexByte(content, '>')
			if close < 0 {
				break
			}
			fields := strings.Split(content[:close], ",")
			content = content[close+1:]
			if len(fields) < 2 {
				continue
			}
			from, to, ok := kugouSpan(fields[0], fields[1])
			if !ok {
				continue
			}
			wordEnd := strings.IndexByte(content, '<')
			if wordEnd < 0 {
				wordEnd = len(content)
			}
			line.Words = append(line.Words, corelyrics.Word{
				Start: start + from,
				End:   start + to,
				Text:  html.UnescapeString(content[:wordEnd]),
			})
			content = content[wordEnd:]
		}
		line.Words = trimKugouWords(line.Words)
		for _, word := range line.Words {
			line.Text += word.Text
		}
		if line.Text == "" {
			continue
		}
		wordCount += len(line.Words)
		if len(lines) >= corelyrics.MaxLines || wordCount > corelyrics.MaxWords {
			return nil, corelyrics.ErrTooLarge
		}
		lines = append(lines, line)
	}
	sort.SliceStable(lines, func(i, j int) bool { return lines[i].Start < lines[j].Start })
	plain := make([]string, len(lines))
	for index, line := range lines {
		plain[index] = line.Text
	}
	return &corelyrics.Lyrics{Synced: lines, Plain: strings.Join(plain, "\n")}, nil
}

func kugouSpan(offset, length string) (corelyrics.Seconds, corelyrics.Seconds, bool) {
	startMS, err := strconv.ParseInt(offset, 10, 64)
	if err != nil || startMS < 0 {
		return 0, 0, false
	}
	lengthMS, err := strconv.ParseInt(length, 10, 64)
	if err != nil || lengthMS < 0 {
		return 0, 0, false
	}
	start := corelyrics.Seconds(float64(startMS) / 1000)
	return start, start + corelyrics.Seconds(float64(lengthMS)/1000), true
}

func trimKugouWords(words []corelyrics.Word) []corelyrics.Word {
	for len(words) > 0 && strings.TrimSpace(words[0].Text) == "" {
		words = words[1:]
	}
	for len(words) > 0 && strings.TrimSpace(words[len(words)-1].Text) == "" {
		words = words[:len(words)-1]
	}
	return words
}
