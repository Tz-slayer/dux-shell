package lyrics

import (
	"context"
	"fmt"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/duxlabs-dev/dux-go/ipc"
	"github.com/duxlabs-dev/dux-go/ipc/params"
	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/duxlabs-dev/dux-shell/core/internal/lowprio"
	"github.com/duxlabs-dev/dux-shell/core/internal/plugins"
	"github.com/duxlabs-dev/dux-shell/core/internal/utils"
)

func HandleRequest(ctx context.Context, conn *ipc.ConnWriter, req ipc.Request) {
	switch req.Method {
	case "lyrics.get":
		handleGet(ctx, conn, req)
	default:
		conn.RespondError(req.ID, fmt.Sprintf("unknown method: %s", req.Method))
	}
}

var client = corelyrics.New(corelyrics.Options{
	CacheDir:  filepath.Join(utils.XDGCacheHome(), "dms", "lyrics"),
	UserAgent: "DuxShell/1 (+https://github.com/duxlabs-dev/dux-shell)",
	Resolve:   resolveSource,
})

const secondaryProviderProbeTimeout = 4 * time.Second

func resolveSource(provider corelyrics.Provider) (corelyrics.Source, bool) {
	if source, ok := nativeSource(provider); ok {
		return source, true
	}
	pluginID, ok := strings.CutPrefix(string(provider), "plugin_")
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
		WordSync:    plugin.WordSync,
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

func handleGet(ctx context.Context, conn *ipc.ConnWriter, req ipc.Request) {
	request := requestFrom(req)
	result, err := lookupProviders(ctx, request)
	if err != nil {
		conn.RespondError(req.ID, err.Error())
		return
	}
	conn.Respond(req.ID, result)
	client.Prune()
}

func lookupProviders(ctx context.Context, request corelyrics.Request) (*corelyrics.Result, error) {
	providers := make([]corelyrics.Provider, 0, len(request.Providers))
	for _, provider := range request.Providers {
		if provider == corelyrics.KuGou {
			provider = kugouProvider
		}
		if !hasProvider(providers, provider) {
			providers = append(providers, provider)
		}
	}
	if len(providers) == 0 {
		return client.Lookup(ctx, request)
	}

	secondaryProviders := make([]corelyrics.Provider, 0, 2)
	otherProviders := make([]corelyrics.Provider, 0, len(providers))
	for _, provider := range providers {
		if provider == qqProvider || provider == neteaseProvider {
			secondaryProviders = append(secondaryProviders, provider)
		} else {
			otherProviders = append(otherProviders, provider)
		}
	}

	results := make([]*corelyrics.Result, len(providers))
	lookupErrors := make([]error, len(providers))
	var otherResult *corelyrics.Result
	var otherErr error
	var wait sync.WaitGroup
	if len(secondaryProviders) > 0 {
		probeCtx, cancel := context.WithTimeout(ctx, secondaryProviderProbeTimeout)
		defer cancel()
		for _, provider := range secondaryProviders {
			index := providerIndex(providers, provider)
			wait.Add(1)
			go func(index int, provider corelyrics.Provider) {
				defer wait.Done()
				providerRequest := request
				providerRequest.Providers = []corelyrics.Provider{provider}
				results[index], lookupErrors[index] = client.Lookup(probeCtx, providerRequest)
			}(index, provider)
		}
	}
	if len(otherProviders) > 0 {
		wait.Add(1)
		go func() {
			defer wait.Done()
			providerRequest := request
			providerRequest.Providers = otherProviders
			otherResult, otherErr = client.Lookup(ctx, providerRequest)
		}()
	}
	wait.Wait()
	if otherResult != nil && otherResult.Found {
		index := providerIndex(providers, otherResult.Source)
		if index < 0 {
			index = 0
		}
		results[index] = otherResult
	}

	result := selectLyricsResult(results)
	if result != nil {
		if result.Source == kugouProvider {
			publicResult := *result
			publicResult.Source = corelyrics.KuGou
			return &publicResult, nil
		}
		return result, nil
	}
	if otherResult != nil {
		return &corelyrics.Result{}, nil
	}
	for index, provider := range providers {
		if (provider == qqProvider || provider == neteaseProvider) && results[index] != nil {
			return &corelyrics.Result{}, nil
		}
	}
	if otherErr != nil {
		return nil, otherErr
	}
	for index, provider := range providers {
		if (provider == qqProvider || provider == neteaseProvider) && lookupErrors[index] != nil {
			return nil, lookupErrors[index]
		}
	}
	return &corelyrics.Result{}, nil
}

func providerIndex(providers []corelyrics.Provider, target corelyrics.Provider) int {
	for index, provider := range providers {
		if provider == target {
			return index
		}
	}
	return -1
}

func requestFrom(req ipc.Request) corelyrics.Request {
	var providers []corelyrics.Provider
	if _, configured := req.Params["providers"]; configured {
		providers = []corelyrics.Provider{}
		for _, id := range params.StringSlice(req.Params, "providers") {
			// Existing settings may still contain the old adapter entry. Treat it
			// as a migration alias so removing the plugin never breaks lookups.
			switch id {
			case "plugin_lyricflow":
				providers = append(providers, qqProvider, neteaseProvider)
			default:
				providers = append(providers, corelyrics.Provider(id))
			}
		}
	} else {
		providers = []corelyrics.Provider{
			qqProvider,
			neteaseProvider,
			corelyrics.BetterLyrics,
			corelyrics.Unison,
			corelyrics.LyricsPlus,
			corelyrics.KuGou,
			corelyrics.LRCLIB,
			corelyrics.YouTubeMusic,
		}
	}
	return corelyrics.Request{
		Title:     params.StringOpt(req.Params, "title", ""),
		Artist:    params.StringOpt(req.Params, "artist", ""),
		Album:     params.StringOpt(req.Params, "album", ""),
		Duration:  time.Duration(params.IntOpt(req.Params, "duration", 0)) * time.Second,
		FileURL:   params.StringOpt(req.Params, "fileUrl", ""),
		CacheOnly: !params.BoolOpt(req.Params, "allowNetwork", false),
		Providers: providers,
	}
}

func hasProvider(providers []corelyrics.Provider, target corelyrics.Provider) bool {
	for _, provider := range providers {
		if provider == target {
			return true
		}
	}
	return false
}
