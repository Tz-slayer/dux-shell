package lyrics

import (
	"strings"
	"unicode"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func selectLyricsResult(results []*corelyrics.Result) *corelyrics.Result {
	var bestSecondary, bestResult, bestWordResult *corelyrics.Result
	bestCoverage, bestSecondaryTier, bestTier := 0, -1, -1
	for _, result := range results {
		if result == nil || !result.Found {
			continue
		}
		if tier := lyricTier(result); tier > bestTier {
			bestResult = result
			bestTier = tier
		}
		if lyricTier(result) == 2 && bestWordResult == nil {
			bestWordResult = result
		}

		coverage := 0
		if hasPrimaryLyrics(result) {
			coverage = secondaryCoverage(result)
		}
		if coverage == 0 {
			continue
		}
		tier := lyricTier(result)
		if coverage > bestCoverage || (coverage == bestCoverage && tier > bestSecondaryTier) {
			bestSecondary = result
			bestCoverage = coverage
			bestSecondaryTier = tier
		}
	}
	if bestSecondary != nil {
		return mergeWordTimings(bestSecondary, bestWordResult)
	}
	return bestResult
}

const (
	wordTimingMatchTolerance = corelyrics.Seconds(1.25)
	maxWordTimingMergeLines  = 8
)

func mergeWordTimings(primary, supplemental *corelyrics.Result) *corelyrics.Result {
	if primary == nil || !primary.Found || supplemental == nil || !supplemental.Found || lyricTier(primary) == 2 {
		return primary
	}

	merged := *primary
	merged.Synced = append([]corelyrics.Line(nil), primary.Synced...)
	used := make([]bool, len(supplemental.Synced))
	for index, line := range merged.Synced {
		if isSecondaryVoice(line.Voice) || len(line.Words) > 0 || strings.TrimSpace(line.Text) == "" {
			continue
		}
		start, end, words, ok := matchingWordGroup(line, supplemental.Synced, used)
		if !ok {
			continue
		}
		line.Words = words
		merged.Synced[index] = line
		for cue := start; cue <= end; cue++ {
			used[cue] = true
		}
	}
	return &merged
}

func matchingWordGroup(line corelyrics.Line, candidates []corelyrics.Line, used []bool) (int, int, []corelyrics.Word, bool) {
	for start := range candidates {
		first := candidates[start]
		if used[start] || len(first.Words) == 0 || isSecondaryVoice(first.Voice) || distance(line.Start, first.Start) > wordTimingMatchTolerance {
			continue
		}

		words := make([]corelyrics.Word, 0, len(first.Words))
		for end := start; end < len(candidates) && end < start+maxWordTimingMergeLines; end++ {
			candidate := candidates[end]
			if used[end] || len(candidate.Words) == 0 || isSecondaryVoice(candidate.Voice) {
				break
			}
			words = append(words, candidate.Words...)
			aligned, ok := alignWordText(line.Text, words)
			if ok {
				return start, end, aligned, true
			}
		}
	}
	return 0, 0, nil, false
}

func alignWordText(text string, source []corelyrics.Word) ([]corelyrics.Word, bool) {
	counts := make([]int, len(source))
	var sourceText strings.Builder
	for index, word := range source {
		sourceText.WriteString(word.Text)
		for _, char := range word.Text {
			if !unicode.IsSpace(char) {
				counts[index]++
			}
		}
	}
	if compactWhitespace(text) != compactWhitespace(sourceText.String()) {
		return nil, false
	}
	return mapTextToWordCues(text, source, counts)
}

func mapTextToWordCues(text string, source []corelyrics.Word, counts []int) ([]corelyrics.Word, bool) {
	words := make([]corelyrics.Word, len(source))
	for index, word := range source {
		words[index] = corelyrics.Word{Start: word.Start, End: word.End}
	}
	wordIndex, remaining := nextTimedWord(counts, 0)
	var leading strings.Builder
	for _, char := range text {
		if unicode.IsSpace(char) {
			if wordIndex < len(words) && words[wordIndex].Text != "" {
				words[wordIndex].Text += string(char)
			} else {
				leading.WriteRune(char)
			}
			continue
		}
		if remaining == 0 {
			wordIndex, remaining = nextTimedWord(counts, wordIndex+1)
		}
		if wordIndex >= len(words) {
			return nil, false
		}
		words[wordIndex].Text += leading.String() + string(char)
		leading.Reset()
		remaining--
	}
	return finishAlignedWords(text, words, leading.String())
}

func nextTimedWord(counts []int, start int) (int, int) {
	for start < len(counts) && counts[start] == 0 {
		start++
	}
	if start == len(counts) {
		return start, 0
	}
	return start, counts[start]
}

func finishAlignedWords(text string, words []corelyrics.Word, leading string) ([]corelyrics.Word, bool) {
	if leading != "" && len(words) > 0 {
		words[0].Text = leading + words[0].Text
	}
	filtered := words[:0]
	var reconstructed strings.Builder
	for _, word := range words {
		if word.Text == "" {
			continue
		}
		filtered = append(filtered, word)
		reconstructed.WriteString(word.Text)
	}
	if reconstructed.String() != text {
		return nil, false
	}
	return filtered, true
}

func compactWhitespace(value string) string {
	var compact strings.Builder
	for _, char := range value {
		if !unicode.IsSpace(char) {
			compact.WriteRune(char)
		}
	}
	return compact.String()
}

func distance(left, right corelyrics.Seconds) corelyrics.Seconds {
	if left > right {
		return left - right
	}
	return right - left
}

func isSecondaryVoice(voice corelyrics.VoiceID) bool {
	switch voice {
	case translationVoice, pronunciationVoice, "translation", "pronunciation":
		return true
	default:
		return false
	}
}

func secondaryCoverage(result *corelyrics.Result) int {
	if result == nil || !result.Found {
		return 0
	}
	translation, pronunciation := false, false
	for _, line := range result.Synced {
		switch line.Voice {
		case translationVoice, "translation":
			translation = true
		case pronunciationVoice, "pronunciation":
			pronunciation = true
		}
	}
	coverage := 0
	if translation {
		coverage++
	}
	if pronunciation {
		coverage++
	}
	return coverage
}

func hasPrimaryLyrics(result *corelyrics.Result) bool {
	if result == nil || !result.Found {
		return false
	}
	for _, line := range result.Synced {
		if !isSecondaryVoice(line.Voice) {
			return true
		}
	}
	return strings.TrimSpace(result.Plain) != ""
}

func lyricTier(result *corelyrics.Result) int {
	if result == nil {
		return 0
	}
	for _, line := range result.Synced {
		if len(line.Words) > 0 {
			return 2
		}
	}
	if len(result.Synced) > 0 || result.Instrumental {
		return 1
	}
	return 0
}
