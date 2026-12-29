package wallpaper

import (
	"crypto/sha1"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"image"
	"image/color"
	_ "image/gif"
	_ "image/jpeg"
	"image/png"
	"math"
	"math/rand"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/duxlabs-dev/dux-shell/core/internal/utils"
	xdraw "golang.org/x/image/draw"
	_ "golang.org/x/image/webp"
)

const (
	glowMaskVersion = 13
	maxAnalyzeWidth = 1920
	maxCacheEntries = 48
)

type GlowMaskRequest struct {
	ImagePath string
	CacheDir  string
	Threshold int
	Colors    string
	Force     bool
}

type GlowMaskResult struct {
	CorePath   string  `json:"core"`
	InfoPath   string  `json:"info"`
	DistPath   string  `json:"dist"`
	ColorsPath string  `json:"colors"`
	Width      int     `json:"width"`
	Height     int     `json:"height"`
	Color      string  `json:"color"`
	Share      float64 `json:"share"`
	Spots      int     `json:"spots"`
	MinX       float64 `json:"minX"`
	MinY       float64 `json:"minY"`
	MaxX       float64 `json:"maxX"`
	MaxY       float64 `json:"maxY"`
	Cached     bool    `json:"cached"`
}

func DefaultGlowCacheDir() string {
	return filepath.Join(utils.XDGCacheHome(), "dms", "wallpaper-glow")
}

func ComputeGlowMask(req GlowMaskRequest) (*GlowMaskResult, error) {
	if req.ImagePath == "" {
		return nil, errors.New("image path is empty")
	}
	colorsMode := "hue"
	if req.Colors == "all" || req.Colors == "light" {
		colorsMode = req.Colors
	}
	threshold := max(0, min(100, req.Threshold))
	cacheRoot := req.CacheDir
	if cacheRoot == "" {
		cacheRoot = DefaultGlowCacheDir()
	}

	st, err := os.Stat(req.ImagePath)
	if err != nil || !st.Mode().IsRegular() {
		return nil, errors.New("image is not a regular file")
	}
	canonical, err := filepath.EvalSymlinks(req.ImagePath)
	if err != nil || canonical == "" {
		canonical = req.ImagePath
	}

	keyInput := fmt.Sprintf("%d|%s|%d|%d|%d|%s",
		glowMaskVersion, canonical, st.Size(), st.ModTime().UnixNano(), threshold, colorsMode)
	sum := sha1.Sum([]byte(keyInput))
	key := hex.EncodeToString(sum[:])[:16]

	outDir := filepath.Join(cacheRoot, key)
	metaPath := filepath.Join(outDir, "meta.json")
	if !req.Force {
		if cached, ok := tryLoadGlowCache(metaPath); ok {
			return cached, nil
		}
	}

	srcImg, err := decodeImageFile(req.ImagePath)
	if err != nil {
		return nil, err
	}
	bounds := srcImg.Bounds()
	origW, origH := bounds.Dx(), bounds.Dy()
	if origW < 8 || origH < 8 {
		return nil, errors.New("image is too small")
	}

	img := srcImg
	if origW > maxAnalyzeWidth {
		scaledH := max(1, int(math.Round(float64(origH)*maxAnalyzeWidth/float64(origW))))
		dst := image.NewNRGBA(image.Rect(0, 0, maxAnalyzeWidth, scaledH))
		xdraw.CatmullRom.Scale(dst, dst.Bounds(), srcImg, bounds, xdraw.Over, nil)
		img = dst
		bounds = dst.Bounds()
	}

	W, H := bounds.Dx(), bounds.Dy()
	if W < 8 || H < 8 {
		return nil, errors.New("image is too small")
	}
	nPix := W * H
	rgb := make([]float32, nPix*3)
	hue := make([]float32, nPix)
	sat := make([]float32, nPix)
	val := make([]float32, nPix)

	const inv255 = float32(1.0 / 255.0)
	for y := range H {
		for x := range W {
			c := color.NRGBAModel.Convert(img.At(bounds.Min.X+x, bounds.Min.Y+y)).(color.NRGBA)
			idx := y*W + x
			r := float32(c.R) * inv255
			g := float32(c.G) * inv255
			b := float32(c.B) * inv255
			rgb[idx*3+0] = r
			rgb[idx*3+1] = g
			rgb[idx*3+2] = b
			hue[idx], sat[idx], val[idx] = rgbToHsv(r, g, b)
		}
	}

	w8 := max(8, W/8)
	h8 := max(8, H/8)
	valSmall := downsampleBox(val, W, H, w8, h8)
	valSmall = gaussianBlur(valSmall, w8, h8, maxf(2.0, float32(w8)*0.025))
	surround := upsampleBilinear(valSmall, w8, h8, W, H)

	contrast := make([]float32, nPix)
	for i := range nPix {
		contrast[i] = val[i] - surround[i]
	}

	t := float32(threshold) / 100.0
	var s0, v0, k0 float32
	glowHue := float32(-1.0)
	candidate := make([]uint8, nPix)

	for range 8 {
		s0 = 0.25 + 0.45*t
		v0 = 0.20 + 0.40*t
		k0 = 0.04 + 0.10*t
		candCount := 0
		for i := range nPix {
			c := sat[i] > s0 && val[i] > v0 &&
				(contrast[i] > k0 || (val[i] > 0.93 && sat[i] > 0.5 && contrast[i] > k0*0.3))
			if c {
				candidate[i] = 1
				candCount++
			} else {
				candidate[i] = 0
			}
		}
		glowHue = -1.0
		if colorsMode == "hue" && candCount > 50 {
			var hist [36]float64
			for i := range nPix {
				if candidate[i] == 0 {
					continue
				}
				bin := max(0, min(35, int(hue[i]/10.0)))
				hist[bin] += float64(sat[i] * val[i])
			}
			bestBin := 0
			bestScore := -1.0
			for b := range 36 {
				prev := (b + 35) % 36
				next := (b + 1) % 36
				s := hist[b] + 0.5*(hist[prev]+hist[next])
				if s > bestScore {
					bestScore = s
					bestBin = b
				}
			}
			glowHue = (float32(bestBin) + 0.5) * 10.0
			candCount = 0
			for i := range nPix {
				if candidate[i] != 0 {
					d := abs32(mod32(hue[i]-glowHue+540.0, 360.0) - 180.0)
					if d >= 28.0 {
						candidate[i] = 0
					} else {
						candCount++
					}
				}
			}
		}
		if float64(candCount)/float64(nPix) <= 0.06 || t >= 1.0 {
			break
		}
		t = minf(1.0, t+0.12)
	}

	core := make([]float32, nPix)
	candFloat := make([]float32, nPix)
	for i := range nPix {
		if candidate[i] != 0 {
			candFloat[i] = 1.0
		}
	}
	densSmall := downsampleBox(candFloat, W, H, w8, h8)
	densSmall = gaussianBlur(densSmall, w8, h8, maxf(2.0, float32(w8)*0.03))
	density := upsampleBilinear(densSmall, w8, h8, W, H)

	coloredCoreCount := 0
	for i := range nPix {
		wSat := ramp(sat[i], s0-0.08, s0+0.22)
		wVal := ramp(val[i], v0-0.08, v0+0.28)
		wCon := maxf(
			ramp(contrast[i], k0*0.4, k0*1.6),
			ramp(val[i], 0.9, 0.97)*ramp(sat[i], 0.45, 0.6)*ramp(contrast[i], k0*0.15, k0*0.5),
		)
		wHue := float32(1.0)
		if glowHue >= 0.0 {
			d := abs32(mod32(hue[i]-glowHue+540.0, 360.0) - 180.0)
			wHue = 1.0 - ramp(d, 18.0, 36.0)
		}
		c := smoothstep01(wSat*wVal*wCon*wHue) * ramp(0.5-density[i], 0.0, 0.3)
		core[i] = c
		if c > 0.15 {
			coloredCoreCount++
		}
	}

	if colorsMode == "light" && float64(coloredCoreCount)/float64(nPix) < 0.003 {
		lv0 := 0.80 + 0.12*t
		lk0 := 0.06 + 0.08*t
		lightCand := make([]float32, nPix)
		for i := range nPix {
			if val[i] > lv0 && contrast[i] > lk0 {
				lightCand[i] = 1.0
			}
		}
		lSmall := downsampleBox(lightCand, W, H, w8, h8)
		lSmall = gaussianBlur(lSmall, w8, h8, maxf(2.0, float32(w8)*0.03))
		lDensity := upsampleBilinear(lSmall, w8, h8, W, H)
		for i := range nPix {
			lc := ramp(val[i], lv0-0.06, lv0+0.08) * ramp(contrast[i], lk0*0.5, lk0*1.5)
			lc = smoothstep01(lc * ramp(0.85-lDensity[i], 0.0, 0.3))
			if lc > core[i] {
				core[i] = lc
			}
		}
	}

	var shareCount, strongCount int
	var sumR, sumG, sumB float64
	for i := range nPix {
		if core[i] > 0.15 {
			shareCount++
		}
		if core[i] > 0.6 {
			sumR += float64(rgb[i*3+0])
			sumG += float64(rgb[i*3+1])
			sumB += float64(rgb[i*3+2])
			strongCount++
		}
	}
	share := float64(shareCount) / float64(nPix)

	var meanR, meanG, meanB float32 = 1.0, 0.55, 0.15
	if strongCount > 20 {
		meanR = float32(sumR / float64(strongCount))
		meanG = float32(sumG / float64(strongCount))
		meanB = float32(sumB / float64(strongCount))
	} else if glowHue >= 0.0 {
		meanR, meanG, meanB = hsvToRgb(glowHue, 0.85, 1.0)
	}
	hh, ss, _ := rgbToHsv(meanR, meanG, meanB)
	glowR, glowG, glowB := hsvToRgb(hh, minf(1.0, ss*1.05), 1.0)

	w4 := max(8, W/4)
	h4 := max(8, H/4)
	n4 := w4 * h4
	core4 := make([]float32, n4)
	mask4 := make([]uint8, n4)
	for y := range h4 {
		for x := range w4 {
			var mx float32
			for dy := range 4 {
				sy := min(H-1, y*4+dy)
				for dx := range 4 {
					sx := min(W-1, x*4+dx)
					if v := core[sy*W+sx]; v > mx {
						mx = v
					}
				}
			}
			idx4 := y*w4 + x
			core4[idx4] = mx
			if mx > 0.04 {
				mask4[idx4] = 1
			}
		}
	}

	joined := dilateSquare(mask4, w4, h4, 3)
	lab, nSpots := labelConnected(joined, w4, h4)

	sizes := make([]float64, max(0, nSpots))
	for i := range n4 {
		if lab[i] >= 0 {
			sizes[lab[i]] += float64(core4[i])
		}
	}

	seed, _ := strconv.ParseUint(key[:8], 16, 32)
	rng := rand.New(rand.NewSource(int64(seed)))

	spectrum := make([]float32, max(0, nSpots))
	phase := make([]float32, max(0, nSpots))
	for i := range spectrum {
		spectrum[i] = 0.5
		phase[i] = rng.Float32()
	}
	if nSpots > 0 {
		order := make([]int, nSpots)
		totalSize := 1e-6
		for i := range nSpots {
			order[i] = i
			totalSize += sizes[i]
		}
		sort.Slice(order, func(i, j int) bool { return sizes[order[i]] > sizes[order[j]] })
		accum := 0.0
		for _, idx := range order {
			shareBefore := accum / totalSize
			accum += sizes[idx]
			var lo, hi float32 = 0.55, 1.0
			if shareBefore < 0.5 {
				lo, hi = 0.0, 0.18
			} else if shareBefore < 0.8 {
				lo, hi = 0.25, 0.55
			}
			spectrum[idx] = lo + (hi-lo)*rng.Float32()
		}
	}

	distN := computeGeodesic(joined, lab, nSpots, w4, h4)

	radius := maxf(2.0, float32(w4)*0.012)
	bNarrow := gaussianBlur(core4, w4, h4, radius)
	bWide := gaussianBlur(core4, w4, h4, radius*3.5)
	bloom := make([]float32, n4)
	bloomAbove := make([]float32, 0, n4/4)
	var maxBloom float32
	for i := range n4 {
		b := 0.8*bNarrow[i] + 0.2*bWide[i]
		bloom[i] = b
		if b > maxBloom {
			maxBloom = b
		}
		if b > 0.01 {
			bloomAbove = append(bloomAbove, b)
		}
	}
	if maxBloom > 0 {
		top := maxBloom
		if len(bloomAbove) > 0 {
			sort.Slice(bloomAbove, func(i, j int) bool { return bloomAbove[i] < bloomAbove[j] })
			pIdx := min(len(bloomAbove)-1, int(math.Floor(0.995*float64(len(bloomAbove)-1))))
			top = bloomAbove[pIdx]
		}
		denom := maxf(top, 1e-4)
		for i := range n4 {
			bn := clamp01(bloom[i] / denom)
			bloom[i] = float32(math.Pow(float64(bn), 0.6)) * clamp01(bn/0.02)
		}
	}

	reach := int(radius*4.0) + 2
	initialSrc := make([]int, n4)
	for i := range n4 {
		if lab[i] >= 0 {
			initialSrc[i] = i
		} else {
			initialSrc[i] = -1
		}
	}
	filledSrc := nearestFill(initialSrc, w4, h4, reach)

	gGrid := make([]float32, n4)
	bGrid := make([]float32, n4)
	distGrid := make([]float32, n4)
	weight := make([]float32, n4)
	for i := range n4 {
		gGrid[i] = 0.5
		srcIdx := filledSrc[i]
		if srcIdx >= 0 {
			l := lab[srcIdx]
			distGrid[i] = distN[srcIdx]
			if l >= 0 && l < nSpots {
				gGrid[i] = spectrum[l]
				bGrid[i] = phase[l]
			}
			w := bloom[i]
			if l >= 0 && 0.02 > w {
				w = 0.02
			}
			weight[i] = w
		} else {
			weight[i] = bloom[i]
		}
	}

	sigma := maxf(4.0, radius*3.0)
	norm := gaussianBlur(weight, w4, h4, sigma)
	smoothField := func(vals []float32, emptyVal float32) []float32 {
		weighted := make([]float32, n4)
		for i := range n4 {
			weighted[i] = vals[i] * weight[i]
		}
		z := gaussianBlur(weighted, w4, h4, sigma)
		outField := make([]float32, n4)
		for i := range n4 {
			if norm[i] > 1e-4 {
				outField[i] = z[i] / norm[i]
			} else {
				outField[i] = emptyVal
			}
		}
		return outField
	}

	gGrid = smoothField(gGrid, 0.5)
	bGrid = smoothField(bGrid, 0.0)
	distGrid = smoothField(distGrid, 0.0)

	cGridR := make([]float32, n4)
	cGridG := make([]float32, n4)
	cGridB := make([]float32, n4)
	blockR := make([]float32, n4)
	blockG := make([]float32, n4)
	blockB := make([]float32, n4)
	for i := range n4 {
		cGridR[i], cGridG[i], cGridB[i] = glowR, glowG, glowB
		blockR[i], blockG[i], blockB[i] = glowR, glowG, glowB
	}
	for y := range h4 {
		for x := range w4 {
			var csum, ar, ag, ab float32
			for dy := range 4 {
				sy := min(H-1, y*4+dy)
				for dx := range 4 {
					sx := min(W-1, x*4+dx)
					idx := sy*W + sx
					cw := core[idx]
					if cw <= 0 {
						continue
					}
					pr, pg, pb := rgb[idx*3+0], rgb[idx*3+1], rgb[idx*3+2]
					m := maxf(maxf(pr, pg), maxf(pb, 0.05))
					ar += (pr / m) * cw
					ag += (pg / m) * cw
					ab += (pb / m) * cw
					csum += cw
				}
			}
			idx4 := y*w4 + x
			if csum > 1e-3 {
				blockR[idx4] = clamp01(ar / csum)
				blockG[idx4] = clamp01(ag / csum)
				blockB[idx4] = clamp01(ab / csum)
			}
		}
	}
	for i := range n4 {
		if srcIdx := filledSrc[i]; srcIdx >= 0 {
			cGridR[i] = blockR[srcIdx]
			cGridG[i] = blockG[srcIdx]
			cGridB[i] = blockB[srcIdx]
		}
	}
	cGridR = smoothField(cGridR, glowR)
	cGridG = smoothField(cGridG, glowG)
	cGridB = smoothField(cGridB, glowB)

	bx0, by0, bx1, by1 := w4, h4, -1, -1
	for y := range h4 {
		for x := range w4 {
			idx4 := y*w4 + x
			if bloom[idx4] >= 0.004 || core4[idx4] > 0.01 {
				bx0 = min(bx0, x)
				by0 = min(by0, y)
				bx1 = max(bx1, x)
				by1 = max(by1, y)
			}
		}
	}
	var minX, minY, maxX, maxY float64
	if bx1 >= bx0 && by1 >= by0 {
		minX = math.Max(0.0, float64(max(0, bx0-2))/float64(w4))
		minY = math.Max(0.0, float64(max(0, by0-2))/float64(h4))
		maxX = math.Min(1.0, float64(min(w4, bx1+3))/float64(w4))
		maxY = math.Min(1.0, float64(min(h4, by1+3))/float64(h4))
	}

	softCore := gaussianBlur(core, W, H, maxf(1.5, float32(W)/900.0))
	coreImg := image.NewGray(image.Rect(0, 0, W, H))
	for y := range H {
		for x := range W {
			coreImg.SetGray(x, y, color.Gray{Y: toByte(softCore[y*W+x])})
		}
	}

	infoImg := image.NewNRGBA(image.Rect(0, 0, w4, h4))
	distImg := image.NewGray(image.Rect(0, 0, w4, h4))
	colorImg := image.NewNRGBA(image.Rect(0, 0, w4, h4))
	for y := range h4 {
		for x := range w4 {
			idx4 := y*w4 + x
			infoImg.SetNRGBA(x, y, color.NRGBA{
				R: toByte(bloom[idx4]),
				G: toByte(gGrid[idx4]),
				B: toByte(bGrid[idx4]),
				A: 255,
			})
			distImg.SetGray(x, y, color.Gray{Y: toByte(distGrid[idx4])})
			colorImg.SetNRGBA(x, y, color.NRGBA{
				R: toByte(cGridR[idx4]),
				G: toByte(cGridG[idx4]),
				B: toByte(cGridB[idx4]),
				A: 255,
			})
		}
	}

	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return nil, err
	}

	res := &GlowMaskResult{
		CorePath:   filepath.Join(outDir, "core.png"),
		InfoPath:   filepath.Join(outDir, "info.png"),
		DistPath:   filepath.Join(outDir, "dist.png"),
		ColorsPath: filepath.Join(outDir, "colors.png"),
		Width:      W,
		Height:     H,
		Color:      formatHexColor(glowR, glowG, glowB),
		Share:      math.Round(share*10000.0) / 10000.0,
		Spots:      nSpots,
		MinX:       minX,
		MinY:       minY,
		MaxX:       maxX,
		MaxY:       maxY,
		Cached:     false,
	}

	if err := savePNGAtomic(coreImg, res.CorePath); err != nil {
		return nil, err
	}
	if err := savePNGAtomic(infoImg, res.InfoPath); err != nil {
		return nil, err
	}
	if err := savePNGAtomic(distImg, res.DistPath); err != nil {
		return nil, err
	}
	if err := savePNGAtomic(colorImg, res.ColorsPath); err != nil {
		return nil, err
	}

	if metaBytes, err := json.Marshal(res); err == nil {
		tmpMeta := metaPath + ".tmp"
		if os.WriteFile(tmpMeta, metaBytes, 0o644) == nil {
			if os.Rename(tmpMeta, metaPath) != nil {
				_ = os.Remove(tmpMeta)
			}
		}
	}
	pruneOldGlowCache(cacheRoot)
	return res, nil
}

func decodeImageFile(path string) (image.Image, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	img, _, err := image.Decode(f)
	if err != nil {
		return nil, fmt.Errorf("failed to decode wallpaper image: %w", err)
	}
	return img, nil
}

func savePNGAtomic(img image.Image, target string) error {
	tmp := target + ".tmp.png"
	f, err := os.Create(tmp)
	if err != nil {
		return err
	}
	enc := png.Encoder{CompressionLevel: png.BestSpeed}
	if err := enc.Encode(f, img); err != nil {
		f.Close()
		_ = os.Remove(tmp)
		return err
	}
	if err := f.Close(); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	if err := os.Rename(tmp, target); err != nil {
		_ = os.Remove(tmp)
		return err
	}
	return nil
}

func tryLoadGlowCache(metaPath string) (*GlowMaskResult, bool) {
	raw, err := os.ReadFile(metaPath)
	if err != nil {
		return nil, false
	}
	var res GlowMaskResult
	if json.Unmarshal(raw, &res) != nil {
		return nil, false
	}
	for _, p := range []string{res.CorePath, res.InfoPath, res.DistPath, res.ColorsPath} {
		st, err := os.Stat(p)
		if err != nil || !st.Mode().IsRegular() {
			return nil, false
		}
	}
	res.Cached = true
	now := time.Now()
	_ = os.Chtimes(metaPath, now, now)
	return &res, true
}

func pruneOldGlowCache(cacheRoot string) {
	entries, err := os.ReadDir(cacheRoot)
	if err != nil || len(entries) <= maxCacheEntries {
		return
	}
	type dirEntry struct {
		path string
		mod  time.Time
	}
	var dirs []dirEntry
	for _, de := range entries {
		if !de.IsDir() {
			continue
		}
		p := filepath.Join(cacheRoot, de.Name())
		info, err := os.Stat(filepath.Join(p, "meta.json"))
		if err != nil {
			info, err = de.Info()
		}
		if err == nil {
			dirs = append(dirs, dirEntry{path: p, mod: info.ModTime()})
		}
	}
	if len(dirs) <= maxCacheEntries {
		return
	}
	sort.Slice(dirs, func(i, j int) bool { return dirs[i].mod.After(dirs[j].mod) })
	for i := maxCacheEntries; i < len(dirs); i++ {
		_ = os.RemoveAll(dirs[i].path)
	}
}

func clamp01(v float32) float32 {
	if v < 0 {
		return 0
	}
	if v > 1 {
		return 1
	}
	return v
}

func toByte(v float32) uint8 {
	return uint8(math.Round(float64(clamp01(v)) * 255.0))
}

func minf(a, b float32) float32 {
	if a < b {
		return a
	}
	return b
}

func maxf(a, b float32) float32 {
	if a > b {
		return a
	}
	return b
}

func abs32(v float32) float32 {
	if v < 0 {
		return -v
	}
	return v
}

func mod32(a, b float32) float32 {
	return float32(math.Mod(float64(a), float64(b)))
}

func ramp(x, a, b float32) float32 {
	return clamp01((x - a) / maxf(1e-6, b-a))
}

func smoothstep01(t float32) float32 {
	t = clamp01(t)
	return t * t * (3.0 - 2.0*t)
}

func rgbToHsv(r, g, b float32) (hDeg, s, v float32) {
	mx := maxf(r, maxf(g, b))
	mn := minf(r, minf(g, b))
	d := mx - mn
	v = mx
	if mx > 1e-6 {
		s = d / mx
	}
	if d <= 1e-6 {
		return 0, s, v
	}
	var h float32
	switch mx {
	case r:
		h = (g - b) / d
		if g < b {
			h += 6
		}
	case g:
		h = (b-r)/d + 2
	default:
		h = (r-g)/d + 4
	}
	return h * 60.0, s, v
}

func hsvToRgb(hDeg, s, v float32) (r, g, b float32) {
	h := mod32(mod32(hDeg, 360.0)+360.0, 360.0) / 60.0
	sector := int(math.Floor(float64(h))) % 6
	f := h - float32(math.Floor(float64(h)))
	p := v * (1.0 - s)
	q := v * (1.0 - f*s)
	t := v * (1.0 - (1.0-f)*s)
	switch sector {
	case 0:
		return v, t, p
	case 1:
		return q, v, p
	case 2:
		return p, v, t
	case 3:
		return p, q, v
	case 4:
		return t, p, v
	default:
		return v, p, q
	}
}

func formatHexColor(r, g, b float32) string {
	return fmt.Sprintf("#%02x%02x%02x", toByte(r), toByte(g), toByte(b))
}

func downsampleBox(src []float32, srcW, srcH, dstW, dstH int) []float32 {
	dst := make([]float32, dstW*dstH)
	scaleX := float32(srcW) / float32(dstW)
	scaleY := float32(srcH) / float32(dstH)
	for y := range dstH {
		y0 := max(0, int(math.Floor(float64(float32(y)*scaleY))))
		y1 := min(srcH, max(y0+1, int(math.Ceil(float64(float32(y+1)*scaleY)))))
		for x := range dstW {
			x0 := max(0, int(math.Floor(float64(float32(x)*scaleX))))
			x1 := min(srcW, max(x0+1, int(math.Ceil(float64(float32(x+1)*scaleX)))))
			var sum float32
			var cnt int
			for sy := y0; sy < y1; sy++ {
				row := src[sy*srcW:]
				for sx := x0; sx < x1; sx++ {
					sum += row[sx]
					cnt++
				}
			}
			if cnt > 0 {
				dst[y*dstW+x] = sum / float32(cnt)
			}
		}
	}
	return dst
}

func upsampleBilinear(src []float32, srcW, srcH, dstW, dstH int) []float32 {
	dst := make([]float32, dstW*dstH)
	var rx, ry float32
	if dstW > 1 {
		rx = float32(srcW-1) / float32(dstW-1)
	}
	if dstH > 1 {
		ry = float32(srcH-1) / float32(dstH-1)
	}
	for y := range dstH {
		fy := float32(y) * ry
		y0 := min(srcH-1, int(fy))
		y1 := min(srcH-1, y0+1)
		wy := fy - float32(y0)
		row0 := src[y0*srcW:]
		row1 := src[y1*srcW:]
		outRow := dst[y*dstW:]
		for x := range dstW {
			fx := float32(x) * rx
			x0 := min(srcW-1, int(fx))
			x1 := min(srcW-1, x0+1)
			wx := fx - float32(x0)
			a := row0[x0] + (row0[x1]-row0[x0])*wx
			b := row1[x0] + (row1[x1]-row1[x0])*wx
			outRow[x] = a + (b-a)*wy
		}
	}
	return dst
}

func gaussianBlur(src []float32, w, h int, sigma float32) []float32 {
	if sigma <= 0.1 {
		out := make([]float32, len(src))
		copy(out, src)
		return out
	}
	r := max(1, int(math.Ceil(float64(sigma)*2.5)))
	k := make([]float32, 2*r+1)
	var kSum float32
	denom := 2.0 * sigma * sigma
	for d := -r; d <= r; d++ {
		v := float32(math.Exp(-float64(d*d) / float64(denom)))
		k[d+r] = v
		kSum += v
	}
	for i := range k {
		k[i] /= kSum
	}

	tmp := make([]float32, w*h)
	for y := range h {
		inRow := src[y*w:]
		outRow := tmp[y*w:]
		for x := range w {
			var acc float32
			dMin := max(-r, -x)
			dMax := min(r, w-1-x)
			for d := dMin; d <= dMax; d++ {
				acc += inRow[x+d] * k[d+r]
			}
			outRow[x] = acc
		}
	}

	dst := make([]float32, w*h)
	for y := range h {
		dMin := max(-r, -y)
		dMax := min(r, h-1-y)
		outRow := dst[y*w:]
		for d := dMin; d <= dMax; d++ {
			wgt := k[d+r]
			inRow := tmp[(y+d)*w:]
			for x := range w {
				outRow[x] += inRow[x] * wgt
			}
		}
	}
	return dst
}

func dilateSquare(mask []uint8, w, h, rounds int) []uint8 {
	cur := append([]uint8(nil), mask...)
	next := make([]uint8, len(cur))
	for range rounds {
		clear(next)
		for y := range h {
			for x := range w {
				if cur[y*w+x] == 0 {
					continue
				}
				y0, y1 := max(0, y-1), min(h-1, y+1)
				x0, x1 := max(0, x-1), min(w-1, x+1)
				for ny := y0; ny <= y1; ny++ {
					for nx := x0; nx <= x1; nx++ {
						next[ny*w+nx] = 1
					}
				}
			}
		}
		cur, next = next, cur
	}
	return cur
}

func labelConnected(mask []uint8, w, h int) ([]int, int) {
	nPix := w * h
	out := make([]int, nPix)
	parent := make([]int, nPix)
	for i := range nPix {
		out[i] = -1
		parent[i] = -1
	}
	findRoot := func(a int) int {
		for parent[a] != a {
			parent[a] = parent[parent[a]]
			a = parent[a]
		}
		return a
	}
	unite := func(a, b int) {
		ra, rb := findRoot(a), findRoot(b)
		if ra != rb {
			if ra < rb {
				parent[rb] = ra
			} else {
				parent[ra] = rb
			}
		}
	}
	for y := range h {
		for x := range w {
			idx := y*w + x
			if mask[idx] == 0 {
				continue
			}
			parent[idx] = idx
			if x > 0 && mask[idx-1] != 0 {
				unite(idx, idx-1)
			}
			if y > 0 && mask[idx-w] != 0 {
				unite(idx, idx-w)
			}
		}
	}
	remap := make([]int, nPix)
	for i := range remap {
		remap[i] = -1
	}
	nextID := 0
	for i := range nPix {
		if mask[i] == 0 {
			continue
		}
		root := findRoot(i)
		if remap[root] < 0 {
			remap[root] = nextID
			nextID++
		}
		out[i] = remap[root]
	}
	return out, nextID
}

func computeGeodesic(mask []uint8, lab []int, nLabels, w, h int) []float32 {
	nPix := w * h
	distN := make([]float32, nPix)
	if nLabels <= 0 {
		return distN
	}
	bestStart := make([]int, nLabels)
	bestBorder := make([]int, nLabels)
	for i := range nLabels {
		bestStart[i] = -1
		bestBorder[i] = w + h + 1
	}
	for y := range h {
		by := min(y, h-1-y)
		for x := range w {
			idx := y*w + x
			l := lab[idx]
			if l < 0 {
				continue
			}
			b := min(by, min(x, w-1-x))
			if b < bestBorder[l] {
				bestBorder[l] = b
				bestStart[l] = idx
			}
		}
	}
	dist := make([]int, nPix)
	for i := range dist {
		dist[i] = -1
	}
	q := make([]int, 0, nPix/8)
	for _, start := range bestStart {
		if start >= 0 {
			dist[start] = 0
			q = append(q, start)
		}
	}
	dx := [4]int{-1, 1, 0, 0}
	dy := [4]int{0, 0, -1, 1}
	for head := 0; head < len(q); head++ {
		idx := q[head]
		x, y := idx%w, idx/w
		dNext := dist[idx] + 1
		for dir := range 4 {
			nx, ny := x+dx[dir], y+dy[dir]
			if nx < 0 || nx >= w || ny < 0 || ny >= h {
				continue
			}
			nIdx := ny*w + nx
			if mask[nIdx] != 0 && dist[nIdx] < 0 {
				dist[nIdx] = dNext
				q = append(q, nIdx)
			}
		}
	}
	halfDiag := 0.5 * float32(math.Hypot(float64(w), float64(h)))
	invHalfDiag := float32(1.0)
	if halfDiag > 1e-6 {
		invHalfDiag = 1.0 / halfDiag
	}
	for i := range nPix {
		if dist[i] >= 0 {
			distN[i] = clamp01(float32(dist[i]) * invHalfDiag)
		}
	}
	return distN
}

func nearestFill(initialSource []int, w, h, maxReach int) []int {
	nPix := w * h
	out := append([]int(nil), initialSource...)
	steps := make([]int, nPix)
	q := make([]int, 0, nPix/8)
	for i := range nPix {
		if out[i] >= 0 {
			steps[i] = 0
			q = append(q, i)
		} else {
			steps[i] = maxReach + 1
		}
	}
	dx := [4]int{-1, 1, 0, 0}
	dy := [4]int{0, 0, -1, 1}
	for head := 0; head < len(q); head++ {
		idx := q[head]
		nextStep := steps[idx] + 1
		if nextStep > maxReach {
			continue
		}
		x, y := idx%w, idx/w
		for dir := range 4 {
			nx, ny := x+dx[dir], y+dy[dir]
			if nx < 0 || nx >= w || ny < 0 || ny >= h {
				continue
			}
			nIdx := ny*w + nx
			if out[nIdx] < 0 {
				out[nIdx] = out[idx]
				steps[nIdx] = nextStep
				q = append(q, nIdx)
			}
		}
	}
	return out
}

func isValidColorsMode(m string) bool {
	m = strings.TrimSpace(m)
	return m == "" || m == "hue" || m == "all" || m == "light"
}
