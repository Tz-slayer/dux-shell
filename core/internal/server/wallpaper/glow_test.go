package wallpaper

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestComputeGlowMaskGeneratesAndCachesTextures(t *testing.T) {
	tmp := t.TempDir()
	imgPath := filepath.Join(tmp, "wall.png")
	cacheDir := filepath.Join(tmp, "cache")

	img := image.NewNRGBA(image.Rect(0, 0, 128, 128))
	for y := range 128 {
		for x := range 128 {
			c := color.NRGBA{R: 12, G: 14, B: 20, A: 255}
			if x >= 44 && x < 84 && y >= 44 && y < 84 {
				c = color.NRGBA{R: 255, G: 120, B: 20, A: 255}
			}
			img.SetNRGBA(x, y, c)
		}
	}
	f, err := os.Create(imgPath)
	require.NoError(t, err)
	require.NoError(t, png.Encode(f, img))
	require.NoError(t, f.Close())

	res1, err := ComputeGlowMask(GlowMaskRequest{
		ImagePath: imgPath,
		CacheDir:  cacheDir,
		Threshold: 30,
		Colors:    "hue",
	})
	require.NoError(t, err)
	assert.False(t, res1.Cached)
	assert.Equal(t, 128, res1.Width)
	assert.Equal(t, 128, res1.Height)
	assert.Greater(t, res1.Spots, 0)
	assert.Greater(t, res1.Share, 0.0)
	assert.FileExists(t, res1.CorePath)
	assert.FileExists(t, res1.InfoPath)
	assert.FileExists(t, res1.DistPath)
	assert.FileExists(t, res1.ColorsPath)

	res2, err := ComputeGlowMask(GlowMaskRequest{
		ImagePath: imgPath,
		CacheDir:  cacheDir,
		Threshold: 30,
		Colors:    "hue",
	})
	require.NoError(t, err)
	assert.True(t, res2.Cached)
	assert.Equal(t, res1.CorePath, res2.CorePath)
}
