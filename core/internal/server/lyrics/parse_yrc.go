package lyrics

import (
	"fmt"
	"html"
	"regexp"
	"sort"
	"strconv"
	"strings"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

const (
	maxYRCBytes = 2 << 20
	maxYRCLines = 20000
	maxYRCMS    = int64(24 * 60 * 60 * 1000)
)

var (
	yrcLinePattern = regexp.MustCompile(`^\[(\d+),(\d+)\](.*)$`)
	yrcWordPattern = regexp.MustCompile(`\((\d+),(\d+),\d+\)`)
)

func parseYRC(source string) (*corelyrics.Lyrics, error) {
	if len(source) == 0 || len(source) > maxYRCBytes {
		return nil, fmt.Errorf("invalid YRC size")
	}
	rows := strings.Split(source, "\n")
	if len(rows) > maxYRCLines {
		return nil, fmt.Errorf("too many YRC lines")
	}

	lyrics := &corelyrics.Lyrics{}
	wordTimedLines := 0
	for _, raw := range rows {
		line, ok, err := parseYRCLine(strings.TrimSuffix(raw, "\r"))
		if err != nil {
			return nil, err
		}
		if !ok {
			continue
		}
		if len(line.Words) > 0 {
			wordTimedLines++
		}
		lyrics.Synced = append(lyrics.Synced, line)
	}
	if wordTimedLines == 0 {
		return nil, fmt.Errorf("YRC has no word timing")
	}
	sort.SliceStable(lyrics.Synced, func(i, j int) bool {
		return lyrics.Synced[i].Start < lyrics.Synced[j].Start
	})
	return lyrics, nil
}

func parseYRCLine(raw string) (corelyrics.Line, bool, error) {
	match := yrcLinePattern.FindStringSubmatch(raw)
	if match == nil {
		return corelyrics.Line{}, false, nil
	}
	startMS, err := parseYRCNumber(match[1])
	if err != nil {
		return corelyrics.Line{}, false, err
	}
	durationMS, err := parseYRCNumber(match[2])
	if err != nil || startMS+durationMS > maxYRCMS {
		return corelyrics.Line{}, false, fmt.Errorf("invalid YRC line duration")
	}
	lineStart := corelyrics.Seconds(float64(startMS) / 1000)
	lineEnd := corelyrics.Seconds(float64(startMS+durationMS) / 1000)
	line := corelyrics.Line{Start: lineStart, End: lineEnd}

	body := match[3]
	cues := yrcWordPattern.FindAllStringSubmatchIndex(body, -1)
	if len(cues) == 0 {
		line.Text = html.UnescapeString(body)
		return line, strings.TrimSpace(line.Text) != "", nil
	}
	for index, cue := range cues {
		startMS, err := parseYRCNumber(body[cue[2]:cue[3]])
		if err != nil {
			return corelyrics.Line{}, false, err
		}
		durationMS, err := parseYRCNumber(body[cue[4]:cue[5]])
		if err != nil || startMS+durationMS > maxYRCMS {
			return corelyrics.Line{}, false, fmt.Errorf("invalid YRC word duration")
		}
		textStart, textEnd := cue[1], len(body)
		if index+1 < len(cues) {
			textEnd = cues[index+1][0]
		}
		wordText := html.UnescapeString(body[textStart:textEnd])
		if index == 0 {
			wordText = html.UnescapeString(body[:cue[0]]) + wordText
		}
		line.Words = append(line.Words, corelyrics.Word{
			Start: corelyrics.Seconds(float64(startMS) / 1000),
			End:   corelyrics.Seconds(float64(startMS+durationMS) / 1000),
			Text:  wordText,
		})
		line.Text += wordText
	}
	if strings.TrimSpace(line.Text) == "" {
		return corelyrics.Line{}, false, nil
	}
	return line, true, nil
}

func parseYRCNumber(value string) (int64, error) {
	parsed, err := strconv.ParseInt(value, 10, 64)
	if err != nil || parsed < 0 || parsed > maxYRCMS {
		return 0, fmt.Errorf("invalid YRC timestamp")
	}
	return parsed, nil
}
