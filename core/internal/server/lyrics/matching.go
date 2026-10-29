package lyrics

import (
	"strings"
	"sync"
	"unicode"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/gojp/kana"
	"github.com/longbridgeapp/opencc"
)

var (
	traditionalToSimplifiedOnce sync.Once
	traditionalToSimplified     *opencc.OpenCC
)

func chooseNativeSong[T any](req corelyrics.Request, songs []T, fields func(T) (string, []string, string, int64, bool)) *T {
	wantedArtists := nativeCredits(req.Artist)
	var best *T
	var bestRank [3]int
	for index := range songs {
		title, artists, album, durationMS, valid := fields(songs[index])
		if !valid {
			continue
		}
		if !nativeCandidateTitleMatches(req, title, artists, album, durationMS) {
			continue
		}
		artistMatch := nativeArtistMatches(wantedArtists, artists)
		artistVariant := !artistMatch && nativeArtistScriptVariant(wantedArtists, artists)
		durationKnown := req.Duration > 0 && durationMS > 0
		durationGap := int64(1 << 62)
		if durationKnown {
			want := req.Duration.Milliseconds()
			durationGap = want - durationMS
			if durationGap < 0 {
				durationGap = -durationGap
			}
			if durationGap > 5000 {
				continue
			}
		}
		albumMatch := nativeFold(req.Album) != "" && nativeScriptMatches(req.Album, album)
		if len(wantedArtists) > 0 && !artistMatch && !artistVariant {
			continue
		}
		if len(wantedArtists) > 0 && artistVariant && (!albumMatch || !durationKnown || durationGap > 5000) {
			continue
		}
		artistRank := 0
		if artistMatch {
			artistRank = 5
		} else if artistVariant {
			artistRank = 3
		}
		albumRank := 0
		if albumMatch {
			albumRank = 4
		}
		durationRank := 0
		if durationKnown {
			durationRank = 2
		}
		candidateRank := [3]int{artistRank, albumRank + durationRank, -int(minInt64(durationGap, int64(1<<31-1)))}
		if best == nil || candidateRank[0] > bestRank[0] ||
			(candidateRank[0] == bestRank[0] && candidateRank[1] > bestRank[1]) ||
			(candidateRank[0] == bestRank[0] && candidateRank[1] == bestRank[1] && candidateRank[2] > bestRank[2]) {
			candidate := songs[index]
			best = &candidate
			bestRank = candidateRank
		}
	}
	return best
}

func preferNativeSong[T any](req corelyrics.Request, current, candidate *T, fields func(T) (string, []string, string, int64, bool)) *T {
	if current == nil {
		return candidate
	}
	if candidate == nil {
		return current
	}
	return chooseNativeSong(req, []T{*current, *candidate}, fields)
}

func nativeSongIsStrong[T any](req corelyrics.Request, song *T, fields func(T) (string, []string, string, int64, bool), queryIndex int) bool {
	if song == nil {
		return false
	}
	title, artists, album, durationMS, valid := fields(*song)
	if !valid || !nativeCandidateTitleMatches(req, title, artists, album, durationMS) {
		return false
	}
	artistMatch := nativeArtistMatches(nativeCredits(req.Artist), artists)
	artistVariant := !artistMatch && nativeArtistScriptVariant(nativeCredits(req.Artist), artists)
	albumMatch := nativeFold(req.Album) != "" && nativeScriptMatches(req.Album, album)
	durationKnown := req.Duration > 0 && durationMS > 0
	if durationKnown {
		gap := req.Duration.Milliseconds() - durationMS
		if gap < 0 {
			gap = -gap
		}
		if gap > 2000 {
			return false
		}
	}
	if nativeFold(req.Album) != "" {
		return albumMatch && (artistMatch || (artistVariant && durationKnown && queryIndex == len(nativeSearchQueries(req))-1))
	}
	return artistMatch
}

func nativeSearchQueries(req corelyrics.Request) []string {
	unique := make([]string, 0, 5)
	seen := make(map[string]struct{}, 12)
	for _, title := range nativeTitleVariants(req.Title) {
		artist := req.Artist
		if title != strings.TrimSpace(req.Title) &&
			nativeFold(title) == nativeFold(convertTraditionalToSimplified(req.Title)) {
			if !containsKana(artist) {
				artist = convertTraditionalToSimplified(artist)
			}
		}
		variants := []string{strings.Join(nonEmptyStrings(title, artist), " ")}
		if title == strings.TrimSpace(req.Title) {
			variants = []string{
				strings.Join(nonEmptyStrings(title, req.Artist, req.Album), " "),
				strings.Join(nonEmptyStrings(title, req.Artist), " "),
				strings.Join(nonEmptyStrings(title, req.Album), " "),
				strings.TrimSpace(title),
			}
		}
		for _, query := range variants {
			if query == "" {
				continue
			}
			if _, exists := seen[query]; exists {
				continue
			}
			seen[query] = struct{}{}
			unique = append(unique, query)
		}
		if title != strings.TrimSpace(req.Title) {
			break
		}
	}
	return unique
}

func nativeTitleVariants(title string) []string {
	variants := []string{strings.TrimSpace(title)}
	add := func(variant string) {
		variant = strings.TrimSpace(variant)
		if variant == "" {
			return
		}
		for _, existing := range variants {
			if nativeFold(existing) == nativeFold(variant) {
				return
			}
		}
		variants = append(variants, variant)
	}

	if !containsKana(title) {
		if simplified := convertTraditionalToSimplified(title); simplified != title {
			add(simplified)
		}
	}
	if isRomajiTitle(title) {
		romaji := kana.NormalizeRomaji(nativeFold(title))
		kanaTitle := kana.RomajiToHiragana(romaji)
		if kana.IsKana(kanaTitle) && nativeFold(kana.KanaToRomaji(kanaTitle)) == nativeFold(romaji) {
			add(kanaTitle)
		}
	}
	return variants
}

func nativeTitleMatches(left, right string) bool {
	leftFold, rightFold := nativeFold(left), nativeFold(right)
	if leftFold == "" || rightFold == "" {
		return false
	}
	if leftFold == rightFold {
		return true
	}
	if containsKana(left) && isRomajiTitle(right) {
		return nativeJapaneseRomaji(left) == nativeJapaneseRomaji(right)
	}
	if containsKana(right) && isRomajiTitle(left) {
		return nativeJapaneseRomaji(left) == nativeJapaneseRomaji(right)
	}
	return false
}

func nativeCandidateTitleMatches(req corelyrics.Request, title string, artists []string, album string, durationMS int64) bool {
	if nativeTitleMatches(req.Title, title) {
		return true
	}
	artistMatches := nativeArtistMatches(nativeCredits(req.Artist), artists)
	if !artistMatches {
		artistMatches = nativeArtistScriptVariant(nativeCredits(req.Artist), artists)
	}
	durationGap := req.Duration.Milliseconds() - durationMS
	if durationGap < 0 {
		durationGap = -durationGap
	}
	if !containsKana(req.Title) && !containsKana(title) &&
		nativeFold(convertTraditionalToSimplified(req.Title)) == nativeFold(convertTraditionalToSimplified(title)) &&
		hasChineseScriptSignal(req) && artistMatches && durationMS > 0 && req.Duration > 0 && durationGap <= 2000 {
		return true
	}
	if !isRomajiTitle(req.Title) || !containsHan(title) || !artistMatches {
		return false
	}
	if nativeFold(req.Album) == "" || !nativeScriptMatches(req.Album, album) || req.Duration <= 0 || durationMS <= 0 {
		return false
	}
	return durationGap <= 2000
}

func hasChineseScriptSignal(req corelyrics.Request) bool {
	for _, value := range []string{req.Artist, req.Album} {
		if value != "" && !containsKana(value) && convertTraditionalToSimplified(value) != value {
			return true
		}
	}
	return false
}

func nativeJapaneseRomaji(value string) string {
	if containsKana(value) {
		return nativeFold(kana.KanaToRomaji(nativeFold(value)))
	}
	return nativeFold(kana.NormalizeRomaji(nativeFold(value)))
}

func isRomajiTitle(value string) bool {
	compact := nativeFold(value)
	if compact == "" || !kana.IsLatin(strings.ToLower(strings.TrimSpace(value))) {
		return false
	}
	converted := kana.RomajiToHiragana(kana.NormalizeRomaji(compact))
	return kana.IsKana(converted) && nativeFold(kana.KanaToRomaji(converted)) == nativeFold(compact)
}

func containsKana(value string) bool {
	for _, character := range value {
		if unicode.In(character, unicode.Hiragana, unicode.Katakana) {
			return true
		}
	}
	return false
}

func containsHan(value string) bool {
	for _, character := range value {
		if unicode.Is(unicode.Han, character) {
			return true
		}
	}
	return false
}

func convertTraditionalToSimplified(value string) string {
	traditionalToSimplifiedOnce.Do(func() {
		traditionalToSimplified, _ = opencc.New("t2s")
	})
	if traditionalToSimplified == nil {
		return value
	}
	converted, err := traditionalToSimplified.Convert(value)
	if err != nil {
		return value
	}
	return converted
}

func nonEmptyStrings(values ...string) []string {
	result := make([]string, 0, len(values))
	for _, value := range values {
		if value = strings.TrimSpace(value); value != "" {
			result = append(result, value)
		}
	}
	return result
}

func nativeFold(value string) string {
	var folded strings.Builder
	for _, character := range strings.ToLower(value) {
		if unicode.IsLetter(character) || unicode.IsNumber(character) {
			folded.WriteRune(character)
		}
	}
	return folded.String()
}

func nativeCredits(value string) []string {
	lower := strings.ToLower(value)
	for _, marker := range []string{" feat. ", " feat ", " ft. ", " ft ", " with "} {
		lower = strings.ReplaceAll(lower, marker, ",")
	}
	return strings.FieldsFunc(lower, func(character rune) bool {
		switch character {
		case ',', '，', '&', '+', '/', ';', '、':
			return true
		default:
			return false
		}
	})
}

func nativeArtistMatches(wanted []string, candidates []string) bool {
	for _, want := range wanted {
		want = nativeFold(want)
		for _, candidate := range candidates {
			candidate = nativeFold(candidate)
			if want == "" || candidate == "" {
				continue
			}
			if want == candidate {
				return true
			}
		}
	}
	return false
}

func nativeArtistScriptVariant(wanted []string, candidates []string) bool {
	for _, want := range wanted {
		if !containsHan(want) || containsKana(want) {
			continue
		}
		for _, candidate := range candidates {
			if nativeScriptMatches(want, candidate) && nativeFold(want) != nativeFold(candidate) {
				return true
			}
		}
	}
	return false
}

func nativeScriptMatches(left, right string) bool {
	leftFold, rightFold := nativeFold(left), nativeFold(right)
	if leftFold == rightFold {
		return leftFold != ""
	}
	if containsKana(left) || containsKana(right) {
		return false
	}
	return nativeFold(convertTraditionalToSimplified(left)) == nativeFold(convertTraditionalToSimplified(right))
}

func isASCII(value string) bool {
	for _, character := range value {
		if character > unicode.MaxASCII {
			return false
		}
	}
	return true
}

func minInt64(left, right int64) int64 {
	if left < right {
		return left
	}
	return right
}
