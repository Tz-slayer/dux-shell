package lyrics

import (
	"bytes"
	"compress/zlib"
	"strings"
	"testing"
	"time"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func TestAttachSecondaryLinesAlignsWithoutDuplicatingRows(t *testing.T) {
	primary := &corelyrics.Lyrics{
		Synced: []corelyrics.Line{
			{Start: 1, End: 3, Text: "one"},
			{Start: 4, End: 6, Text: "two"},
		},
	}
	secondary := &corelyrics.Lyrics{
		Synced: []corelyrics.Line{
			{Start: 1.2, End: 3.1, Text: "一"},
			{Start: 1.3, End: 3.2, Text: "重复候选"},
			{Start: 4.1, End: 6.1, Text: "二"},
		},
	}

	attachSecondaryLines(primary, secondary, translationVoice)

	if len(primary.Synced) != 4 {
		t.Fatalf("got %d lines, want 4", len(primary.Synced))
	}
	if got := primary.Synced[3].Text; got != "二" {
		t.Fatalf("second secondary row got %q, want %q", got, "二")
	}
	if got := primary.Synced[0].Voice; got != "" {
		t.Fatalf("primary row voice = %q, want empty", got)
	}
	if got := primary.Synced[1].Voice; got != translationVoice {
		t.Fatalf("secondary row voice = %q, want %q", got, translationVoice)
	}
	if got := primary.Synced[1].Start; got != 1 {
		t.Fatalf("secondary row start = %v, want 1", got)
	}
}

func TestNativeProviderIDsAreNotPluginIDs(t *testing.T) {
	for _, provider := range []corelyrics.Provider{qqProvider, neteaseProvider, kugouProvider} {
		if source, ok := nativeSource(provider); !ok || source.Fetch == nil {
			t.Fatalf("provider %q was not resolved as a native source", provider)
		}
	}
}

func TestParseKugouLyricsKeepsTitleAndCredits(t *testing.T) {
	lyrics, err := decodeKuGouKRC(encryptKugouTestKRC(t, "[0,1000]<0,500,0>My Song - Artist\n[1000,1000]<0,500,0>詞：Writer\n[2000,1000]<0,500,0>曲：Composer\n[3000,1000]<0,500,0>Line: with punctuation"))
	if err != nil {
		t.Fatal(err)
	}
	want := []string{"My Song - Artist", "詞：Writer", "曲：Composer", "Line: with punctuation"}
	if len(lyrics.Synced) != len(want) {
		t.Fatalf("got %d lines, want %d: %#v", len(lyrics.Synced), len(want), lyrics.Synced)
	}
	for index, text := range want {
		if lyrics.Synced[index].Text != text {
			t.Errorf("line %d = %q, want %q", index, lyrics.Synced[index].Text, text)
		}
	}
	if lyrics.Synced[1].Start != 1 {
		t.Errorf("second line starts at %v, want 1 second", lyrics.Synced[1].Start)
	}
	if lyrics.Plain != strings.Join(want, "\n") {
		t.Fatalf("plain lyrics = %q, want all original lines", lyrics.Plain)
	}
	start, end, ok := kugouSpan("1250", "450")
	if !ok || start != 1.25 || end != 1.7 {
		t.Fatalf("fractional KRC span = (%v, %v, %v), want (1.25, 1.7, true)", start, end, ok)
	}
}

func encryptKugouTestKRC(t *testing.T, text string) []byte {
	t.Helper()
	var compressed bytes.Buffer
	writer := zlib.NewWriter(&compressed)
	if _, err := writer.Write([]byte(text)); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}

	encoded := append([]byte("krc1"), compressed.Bytes()...)
	for index := 4; index < len(encoded); index++ {
		encoded[index] ^= kugouKRCKey[(index-4)%len(kugouKRCKey)]
	}
	return encoded
}

func TestParseProviderLyricsKeepsSecondaryTracksNative(t *testing.T) {
	lyrics, err := parseProviderLyrics(
		"[00:01.00]原文\n[00:04.00]第二句",
		"[00:01.10]翻译\n[00:04.20]第二句翻译",
		"[00:01.05]发音\n[00:04.25]第二句发音",
	)
	if err != nil {
		t.Fatal(err)
	}
	if len(lyrics.Synced) != 6 {
		t.Fatalf("got %d timeline rows, want 6", len(lyrics.Synced))
	}
	if len(lyrics.Voices) != 2 {
		t.Fatalf("got %d voices, want 2", len(lyrics.Voices))
	}
	if lyrics.Synced[1].Voice != pronunciationVoice || lyrics.Synced[2].Voice != translationVoice {
		t.Fatalf("secondary rows were not stably ordered: %#v", lyrics.Synced)
	}
}

func TestNativeCandidateRejectsUnrelatedLatinTitle(t *testing.T) {
	req := corelyrics.Request{Title: "Aino Uta", Artist: "藤川千愛", Duration: 261 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "Ai No Uta", Duration: 261000, Artists: []neteaseArtist{{Name: "Psycho le Cemu"}}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("matched unrelated Latin title candidate: %#v", got)
	}
}

func TestNativeCandidateRejectsSameArtistPartialTitleWithDurationMismatch(t *testing.T) {
	req := corelyrics.Request{Title: "晴天", Artist: "周杰伦", Duration: 269 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "晴天现场版", Duration: 420000, Artists: []neteaseArtist{{Name: "周杰伦"}}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("matched a different-duration recording: %#v", got)
	}
}

func TestNativeCandidateRejectsSameArtistVersionSuffixWithSimilarDuration(t *testing.T) {
	req := corelyrics.Request{Title: "晴天", Artist: "周杰伦", Duration: 269 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "晴天现场版", Duration: 270000, Artists: []neteaseArtist{{Name: "周杰伦"}}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("matched a version-suffixed title as the exact track: %#v", got)
	}
}

func TestNativeCandidateRejectsPartialCJKTitleFromAnotherArtist(t *testing.T) {
	req := corelyrics.Request{Title: "晴天", Artist: "周杰伦", Duration: 269 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "晴天某句", Duration: 269000, Artists: []neteaseArtist{{Name: "其他歌手"}}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("matched partial CJK title from another artist: %#v", got)
	}
}

func TestNativeCandidatePrefersMatchingAlbumAmongEquivalentRecordings(t *testing.T) {
	req := corelyrics.Request{Title: "怪物", Artist: "鈴木雅之", Album: "DISCOVER JAPAN DX", Duration: 291 * time.Second}
	songs := []neteaseSong{
		{ID: 1, Name: "怪物", Duration: 291000, Artists: []neteaseArtist{{Name: "鈴木雅之"}}, Album: neteaseAlbum{Name: "Single Collection"}},
		{ID: 2, Name: "怪物", Duration: 291000, Artists: []neteaseArtist{{Name: "鈴木雅之"}}, Album: neteaseAlbum{Name: "DISCOVER JAPAN DX"}},
	}

	got := chooseNetEaseSong(req, songs)
	if got == nil || got.ID != 2 {
		t.Fatalf("selected candidate = %#v, want album-matched song ID 2", got)
	}
}

func TestNativeSearchQueriesStartWithFullTrackMetadata(t *testing.T) {
	got := nativeSearchQueries(corelyrics.Request{
		Title:  "稻香",
		Artist: "周杰倫",
		Album:  "魔杰座",
	})
	want := []string{"稻香 周杰倫 魔杰座", "稻香 周杰倫", "稻香 魔杰座", "稻香"}
	if len(got) != len(want) {
		t.Fatalf("search queries = %#v, want %#v", got, want)
	}
	for index := range want {
		if got[index] != want[index] {
			t.Fatalf("search query %d = %q, want %q", index, got[index], want[index])
		}
	}
}

func containsString(values []string, target string) bool {
	for _, value := range values {
		if value == target {
			return true
		}
	}
	return false
}

func TestNativeSearchQueriesIncludeSimplifiedChineseTitleVariant(t *testing.T) {
	got := nativeSearchQueries(corelyrics.Request{Title: "童話", Artist: "光良"})
	if !containsString(got, "童话 光良") {
		t.Fatalf("search queries %#v do not include simplified-title query", got)
	}
}

func TestNativeCandidateMatchesTraditionalAndSimplifiedChineseTitles(t *testing.T) {
	req := corelyrics.Request{Title: "童話", Artist: "光良", Album: "十光年精選輯", Duration: 246 * time.Second}
	songs := []neteaseSong{{ID: 4830267, Name: "童话", Duration: 244000, Artists: []neteaseArtist{{Name: "光良"}}}}
	if got := chooseNetEaseSong(req, songs); got == nil || got.ID != 4830267 {
		t.Fatalf("candidate = %#v, want Simplified Chinese match 4830267", got)
	}
}

func TestQQCandidateMatchesCurrentTraditionalChineseSpotifyTrack(t *testing.T) {
	req := corelyrics.Request{Title: "童話", Artist: "光良", Album: "十光年精選輯", Duration: 246 * time.Second}
	songs := []qqSong{{SongID: 4830267, Songmid: "current-song", Songname: "童话", Album: "童话", Interval: 244, Singer: []qqSinger{{Name: "光良"}}}}
	if got := chooseQQSong(req, songs); got == nil || got.SongID != 4830267 {
		t.Fatalf("candidate = %#v, want current QQ candidate 4830267", got)
	}
}

func TestNativeSearchQueriesIncludeKanaVariantForRomajiTitle(t *testing.T) {
	got := nativeSearchQueries(corelyrics.Request{Title: "Yoru ni Kakeru", Artist: "YOASOBI"})
	if !containsString(got, "よるにかける YOASOBI") {
		t.Fatalf("search queries %#v do not include kana query", got)
	}
}

func TestNativeCandidateMatchesRomajiAndKanaTitles(t *testing.T) {
	req := corelyrics.Request{Title: "Yoru ni Kakeru", Artist: "YOASOBI", Duration: 261 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "よるにかける", Duration: 261000, Artists: []neteaseArtist{{Name: "YOASOBI"}}}}
	if got := chooseNetEaseSong(req, songs); got == nil || got.ID != 1 {
		t.Fatalf("candidate = %#v, want kana/romaji match", got)
	}
}

func TestNativeCandidateMatchesRomajiToKanjiOnlyWithStrongMetadata(t *testing.T) {
	req := corelyrics.Request{Title: "Yoru ni Kakeru", Artist: "YOASOBI", Album: "THE BOOK", Duration: 261 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "夜に駆ける", Duration: 261000, Artists: []neteaseArtist{{Name: "YOASOBI"}}, Album: neteaseAlbum{Name: "THE BOOK"}}}
	if got := chooseNetEaseSong(req, songs); got == nil || got.ID != 1 {
		t.Fatalf("candidate = %#v, want kanji match corroborated by exact artist, album and duration", got)
	}
}

func TestNativeCandidateRejectsRomajiToKanjiWithoutStrongMetadata(t *testing.T) {
	req := corelyrics.Request{Title: "Yoru ni Kakeru", Artist: "YOASOBI", Album: "THE BOOK", Duration: 261 * time.Second}
	songs := []neteaseSong{{ID: 1, Name: "夜に駆ける", Duration: 271000, Artists: []neteaseArtist{{Name: "YOASOBI"}}, Album: neteaseAlbum{Name: "Another Album"}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("candidate = %#v; mismatched album and duration must reject title-romanization fallback", got)
	}
}

func TestNativeCandidateDoesNotSimplifyJapaneseTextContainingKana(t *testing.T) {
	if nativeTitleMatches("東京リベンジャーズ", "東京リベンジャーズ") != true {
		t.Fatal("identical Japanese title should match")
	}
	if nativeTitleMatches("東京リベンジャーズ", "东京リベンジャーズ") {
		t.Fatal("Japanese title with kana must not be rewritten as Chinese")
	}
	if nativeTitleMatches("國", "国") {
		t.Fatal("a kanji-only title must not match by Chinese conversion without metadata corroboration")
	}
	req := corelyrics.Request{Title: "國", Artist: "YOASOBI", Album: "東京リベンジャーズ", Duration: 261 * time.Second}
	if nativeCandidateTitleMatches(req, "国", []string{"YOASOBI"}, "東京リベンジャーズ", 261000) {
		t.Fatal("a kanji-only Japanese title must not be accepted as a Chinese script variant")
	}
}

func TestNativeSearchAddsAtMostOneScriptVariantQuery(t *testing.T) {
	got := nativeSearchQueries(corelyrics.Request{Title: "童話", Artist: "光良", Album: "十光年精選輯"})
	if len(got) != 5 {
		t.Fatalf("got %d searches, want 4 original searches and one script variant: %#v", len(got), got)
	}
	if got[4] != "童话 光良" {
		t.Fatalf("variant query = %q, want simplified title plus artist", got[4])
	}
}

func TestNativeCandidateUsesAlbumAndDurationWhenArtistScriptsDiffer(t *testing.T) {
	req := corelyrics.Request{
		Title:    "稻香",
		Artist:   "周杰倫",
		Album:    "魔杰座",
		Duration: 223453 * time.Millisecond,
	}
	songs := []neteaseSong{
		{ID: 185709, Name: "稻香", Duration: 223453, Artists: []neteaseArtist{{Name: "周杰伦"}}, Album: neteaseAlbum{Name: "魔杰座"}},
	}

	got := chooseNetEaseSong(req, songs)
	if got == nil || got.ID != 185709 {
		t.Fatalf("selected candidate = %#v, want exact title/album/duration match 185709", got)
	}
}

func TestNativeCandidatePrefersExactArtistOverScriptNearMatch(t *testing.T) {
	req := corelyrics.Request{Title: "稻香", Artist: "周杰倫", Album: "魔杰座", Duration: 223453 * time.Millisecond}
	songs := []neteaseSong{
		{ID: 185709, Name: "稻香", Duration: 223453, Artists: []neteaseArtist{{Name: "周杰伦"}}, Album: neteaseAlbum{Name: "魔杰座"}},
		{ID: 100, Name: "稻香", Duration: 223453, Artists: []neteaseArtist{{Name: "周杰倫"}}, Album: neteaseAlbum{Name: "compilation"}},
	}
	if got := chooseNetEaseSong(req, songs); got == nil || got.ID != 100 {
		t.Fatalf("selected candidate = %#v, want exact-artist match ID 100", got)
	}
}

func TestNativeCandidateRejectsUnrelatedArtistDespiteAlbumAndDuration(t *testing.T) {
	req := corelyrics.Request{Title: "稻香", Artist: "周杰倫", Album: "魔杰座", Duration: 223453 * time.Millisecond}
	songs := []neteaseSong{{ID: 2, Name: "稻香", Duration: 223453, Artists: []neteaseArtist{{Name: "王菲"}}, Album: neteaseAlbum{Name: "魔杰座"}}}
	if got := chooseNetEaseSong(req, songs); got != nil {
		t.Fatalf("matched unrelated artist based only on album and duration: %#v", got)
	}
}

func TestNativeArtistMatchingUsesFullCredits(t *testing.T) {
	if nativeArtistMatches(nativeCredits("The Weeknd"), []string{"The National"}) {
		t.Fatal("matched an artist using only a shared short token")
	}
	if !nativeArtistMatches(nativeCredits("The Weeknd feat. Daft Punk"), []string{"Daft Punk"}) {
		t.Fatal("did not match a complete featured-artist credit")
	}
}

func TestSecondaryCoverageRequiresAFoundPrimaryTrack(t *testing.T) {
	result := &corelyrics.Result{Lyrics: corelyrics.Lyrics{Synced: []corelyrics.Line{
		{Text: "翻译", Voice: translationVoice},
		{Text: "发音", Voice: pronunciationVoice},
	}}}
	if got := secondaryCoverage(result); got != 0 {
		t.Fatalf("unfound result reported secondary coverage %d, want 0", got)
	}
	result.Found = true
	if got := secondaryCoverage(result); got != 2 {
		t.Fatalf("found result reported secondary coverage %d, want 2", got)
	}
	if hasPrimaryLyrics(result) {
		t.Fatal("secondary-only result was treated as having original lyrics")
	}
}
