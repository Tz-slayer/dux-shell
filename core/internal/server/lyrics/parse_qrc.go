package lyrics

import (
	"encoding/hex"
	"encoding/xml"
	"fmt"
	"io"
	"regexp"
	"sort"
	"strconv"
	"strings"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
	"github.com/duxlabs-dev/dux-shell/core/internal/server/lyrics/qrcdecode"
)

const (
	maxQRCBytes = 2 << 20
	maxQRCLines = 20000
	maxQRCMS    = int64(24 * 60 * 60 * 1000)
)

var (
	qrcLinePattern = regexp.MustCompile(`^\[(\d+),(\d+)\](.*)$`)
	qrcWordPattern = regexp.MustCompile(`\((\d+),(\d+)\)`)
)

func parseQRC(source string) (*corelyrics.Lyrics, error) {
	if source == "" || len(source) > maxQRCBytes {
		return nil, fmt.Errorf("invalid QRC size")
	}
	content, err := qrcContent(source)
	if err != nil {
		return nil, err
	}
	lyrics := &corelyrics.Lyrics{}
	for _, raw := range strings.Split(content, "\n") {
		line, ok, err := parseQRCLine(strings.TrimSuffix(raw, "\r"))
		if err != nil {
			return nil, err
		}
		if ok {
			lyrics.Synced = append(lyrics.Synced, line)
		}
		if len(lyrics.Synced) > maxQRCLines {
			return nil, fmt.Errorf("too many QRC lines")
		}
	}
	if len(lyrics.Synced) == 0 {
		return nil, fmt.Errorf("QRC has no timed lines")
	}
	sort.SliceStable(lyrics.Synced, func(i, j int) bool {
		return lyrics.Synced[i].Start < lyrics.Synced[j].Start
	})
	return lyrics, nil
}

func qrcContent(source string) (string, error) {
	if !strings.Contains(source, "<") {
		return source, nil
	}
	decoder := xml.NewDecoder(strings.NewReader(source))
	for {
		token, err := decoder.Token()
		if err != nil {
			if err == io.EOF {
				break
			}
			return "", fmt.Errorf("decode QRC XML: %w", err)
		}
		start, ok := token.(xml.StartElement)
		if !ok || start.Name.Local != "Lyric_1" {
			continue
		}
		for _, attribute := range start.Attr {
			if attribute.Name.Local == "LyricContent" {
				return attribute.Value, nil
			}
		}
	}
	return "", fmt.Errorf("QRC XML has no lyric content")
}

func parseQRCLine(raw string) (corelyrics.Line, bool, error) {
	match := qrcLinePattern.FindStringSubmatch(raw)
	if match == nil {
		return corelyrics.Line{}, false, nil
	}
	startMS, err := parseQRCNumber(match[1])
	if err != nil {
		return corelyrics.Line{}, false, err
	}
	durationMS, err := parseQRCNumber(match[2])
	if err != nil || startMS+durationMS > maxQRCMS {
		return corelyrics.Line{}, false, fmt.Errorf("invalid QRC line duration")
	}
	line := corelyrics.Line{
		Start: corelyrics.Seconds(float64(startMS) / 1000),
		End:   corelyrics.Seconds(float64(startMS+durationMS) / 1000),
	}
	body := match[3]
	cues := qrcWordPattern.FindAllStringSubmatchIndex(body, -1)
	if len(cues) == 0 {
		line.Text = body
		return line, strings.TrimSpace(line.Text) != "", nil
	}
	textStart := 0
	for _, cue := range cues {
		wordStart, err := parseQRCNumber(body[cue[2]:cue[3]])
		if err != nil {
			return corelyrics.Line{}, false, err
		}
		wordDuration, err := parseQRCNumber(body[cue[4]:cue[5]])
		if err != nil || wordStart+wordDuration > maxQRCMS {
			return corelyrics.Line{}, false, fmt.Errorf("invalid QRC word duration")
		}
		wordText := body[textStart:cue[0]]
		if wordText != "" {
			line.Words = append(line.Words, corelyrics.Word{
				Start: corelyrics.Seconds(float64(wordStart) / 1000),
				End:   corelyrics.Seconds(float64(wordStart+wordDuration) / 1000),
				Text:  wordText,
			})
			line.Text += wordText
		}
		textStart = cue[1]
	}
	if trailing := body[textStart:]; trailing != "" && len(line.Words) > 0 {
		last := len(line.Words) - 1
		line.Words[last].Text += trailing
		line.Text += trailing
	}
	return line, strings.TrimSpace(line.Text) != "", nil
}

func parseQRCNumber(value string) (int64, error) {
	parsed, err := strconv.ParseInt(value, 10, 64)
	if err != nil || parsed < 0 || parsed > maxQRCMS {
		return 0, fmt.Errorf("invalid QRC timestamp")
	}
	return parsed, nil
}

func decryptQRC(ciphertext string) (string, error) {
	if ciphertext == "" || len(ciphertext) > maxQRCBytes*2 || len(ciphertext)%2 != 0 {
		return "", fmt.Errorf("invalid QRC ciphertext size")
	}
	data, err := hex.DecodeString(ciphertext)
	if err != nil {
		return "", fmt.Errorf("decode QRC hex: %w", err)
	}
	if len(data) == 0 || len(data)%8 != 0 {
		return "", fmt.Errorf("invalid QRC ciphertext block size")
	}
	decoded, err := qrcdecode.DecodeQRC(data)
	if err != nil {
		return "", fmt.Errorf("decrypt QRC: %w", err)
	}
	if len(decoded) > maxQRCBytes {
		return "", fmt.Errorf("decoded QRC exceeds size limit")
	}
	return strings.TrimPrefix(string(decoded), "\uFEFF"), nil
}
