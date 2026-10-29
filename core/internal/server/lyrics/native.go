package lyrics

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strings"
	"sync"
	"time"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

const (
	qqProvider      corelyrics.Provider = "qq"
	neteaseProvider corelyrics.Provider = "netease"
	kugouProvider   corelyrics.Provider = "dms-kugou"

	// These are protocol values, not plugin identifiers. Keeping secondary
	// tracks as ordinary native lyric lines lets the existing LyricsOverlay
	// keep its timeline, scrolling and Theme-based rendering path.
	translationVoice   corelyrics.VoiceID = "dms-translation"
	pronunciationVoice corelyrics.VoiceID = "dms-pronunciation"

	secondaryMatchTolerance = corelyrics.Seconds(0.75)
)

var errNativeNotFound = errors.New("native lyrics not found")

type nativeProvider struct {
	http          *http.Client
	qqSessionMu   sync.Mutex
	qqSessionData qqSession
}

func newNativeProvider() *nativeProvider {
	return &nativeProvider{http: &http.Client{
		Transport: &http.Transport{
			Proxy:               http.ProxyFromEnvironment,
			IdleConnTimeout:     90 * time.Second,
			TLSHandshakeTimeout: 10 * time.Second,
		},
	}}
}

var nativeLyricsProvider = newNativeProvider()

func nativeSource(provider corelyrics.Provider) (corelyrics.Source, bool) {
	switch provider {
	case qqProvider:
		return corelyrics.Source{
			Attribution: corelyrics.Attribution{Name: "QQ Music", URL: "https://y.qq.com"},
			Fetch:       nativeLyricsProvider.fetchQQ,
		}, true
	case neteaseProvider:
		return corelyrics.Source{
			Attribution: corelyrics.Attribution{Name: "NetEase Cloud Music", URL: "https://music.163.com"},
			Fetch:       nativeLyricsProvider.fetchNetEase,
		}, true
	case kugouProvider:
		return corelyrics.Source{
			Attribution: corelyrics.Attribution{Name: "KuGou", URL: "https://www.kugou.com"},
			Fetch:       nativeLyricsProvider.fetchKuGou,
		}, true
	default:
		return corelyrics.Source{}, false
	}
}

func (p *nativeProvider) getJSON(ctx context.Context, endpoint string, values url.Values, target any) error {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint+"?"+values.Encode(), nil)
	if err != nil {
		return err
	}
	request.Header.Set("Accept", "application/json")
	request.Header.Set("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36")
	if strings.Contains(endpoint, "y.qq.com") {
		request.Header.Set("Referer", "https://y.qq.com/")
	} else {
		request.Header.Set("Referer", "https://music.163.com/")
	}
	return p.doJSON(request, target)
}

func (p *nativeProvider) doJSON(request *http.Request, target any) error {
	response, err := p.http.Do(request)
	if err != nil {
		return err
	}
	defer response.Body.Close()
	if response.StatusCode < 200 || response.StatusCode >= 300 {
		return fmt.Errorf("lyrics provider returned HTTP %d", response.StatusCode)
	}
	decoder := json.NewDecoder(io.LimitReader(response.Body, 2<<20))
	if err := decoder.Decode(target); err != nil {
		return fmt.Errorf("decode lyrics provider response: %w", err)
	}
	return nil
}

func fieldText(field lyricField) string {
	return field.Lyric
}

type lyricField struct {
	Lyric string `json:"lyric"`
}
