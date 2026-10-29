package lyrics

import (
	"sort"
	"strings"

	corelyrics "github.com/duxlabs-dev/dux-go/lyrics"
)

func parseProviderLyrics(primary, translation, pronunciation string) (*corelyrics.Lyrics, error) {
	parsed, err := corelyrics.ParseLRC([]byte(primary))
	if err != nil {
		return nil, err
	}
	if len(parsed.Synced) == 0 && strings.TrimSpace(parsed.Plain) == "" {
		return nil, errNativeNotFound
	}
	if strings.TrimSpace(translation) != "" {
		secondary, err := corelyrics.ParseLRC([]byte(translation))
		if err == nil {
			attachSecondaryLines(parsed, secondary, translationVoice)
		}
	}
	if strings.TrimSpace(pronunciation) != "" {
		secondary, err := corelyrics.ParseLRC([]byte(pronunciation))
		if err == nil {
			attachSecondaryLines(parsed, secondary, pronunciationVoice)
		}
	}
	return parsed, nil
}

func attachProviderTrack(primary *corelyrics.Lyrics, source string, voice corelyrics.VoiceID) {
	if strings.TrimSpace(source) == "" {
		return
	}
	secondary, err := corelyrics.ParseLRC([]byte(source))
	if err == nil {
		attachSecondaryLines(primary, secondary, voice)
	}
}

func attachSecondaryLines(primary, secondary *corelyrics.Lyrics, voice corelyrics.VoiceID) {
	if primary == nil || secondary == nil || len(primary.Synced) == 0 || len(secondary.Synced) == 0 {
		return
	}
	primaryIndexes := make([]int, 0, len(primary.Synced))
	for index, line := range primary.Synced {
		if line.Voice != translationVoice && line.Voice != pronunciationVoice {
			primaryIndexes = append(primaryIndexes, index)
		}
	}
	used := make(map[int]struct{}, len(secondary.Synced))
	for _, candidate := range secondary.Synced {
		bestIndex := -1
		bestDistance := secondaryMatchTolerance + 1
		for _, index := range primaryIndexes {
			line := primary.Synced[index]
			if _, alreadyUsed := used[index]; alreadyUsed {
				continue
			}
			distance := absSeconds(candidate.Start - line.Start)
			if distance <= secondaryMatchTolerance && distance < bestDistance {
				bestIndex = index
				bestDistance = distance
			}
		}
		if bestIndex < 0 || strings.TrimSpace(candidate.Text) == "" {
			continue
		}
		used[bestIndex] = struct{}{}
		line := primary.Synced[bestIndex]
		primary.Synced = append(primary.Synced, corelyrics.Line{
			Start: line.Start,
			End:   line.End,
			Text:  strings.TrimSpace(candidate.Text),
			Voice: voice,
			Group: line.Group,
		})
	}
	sort.SliceStable(primary.Synced, func(i, j int) bool {
		if primary.Synced[i].Start != primary.Synced[j].Start {
			return primary.Synced[i].Start < primary.Synced[j].Start
		}
		return primary.Synced[i].Voice < primary.Synced[j].Voice
	})
	if primary.Voices == nil {
		primary.Voices = make(map[corelyrics.VoiceID]corelyrics.Voice)
	}
	primary.Voices[voice] = corelyrics.Voice{Name: string(voice)}
}

func absSeconds(value corelyrics.Seconds) corelyrics.Seconds {
	if value < 0 {
		return -value
	}
	return value
}
