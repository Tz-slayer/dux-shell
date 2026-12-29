// Package qtruntimeembed carries libdux-qt-runtime.so inside the dms binary and
// materializes it for dlopen via dankgo/shellapp/shellfs, the same way
// shellembed does for the QML tree.
package qtruntimeembed

import (
	"io/fs"
	"os"
	"path"
	"path/filepath"

	"github.com/duxlabs-dev/dux-go/qtruntime"
	"github.com/duxlabs-dev/dux-go/shellapp/shellfs"
)

const (
	libRoot        = "lib"
	localQtRuntime = "/usr/local/lib/libdux-qt-runtime.so.0"
)

// Available reports whether this binary was built with the embedded runtime
// (the withqtruntime build tag).
func Available() bool {
	info, err := fs.Stat(libFS, path.Join(libRoot, qtruntime.Soname))
	return err == nil && !info.IsDir()
}

// Extract is the qtruntime.Locator for a local /usr/local override or the embedded copy: "" when neither exists.
func Extract() (string, error) {
	if info, err := os.Stat(localQtRuntime); err == nil && info.Mode().IsRegular() {
		return localQtRuntime, nil
	}
	if !Available() {
		return "", nil
	}
	sub, err := fs.Sub(libFS, libRoot)
	if err != nil {
		return "", err
	}
	cacheDir, err := os.UserCacheDir()
	if err != nil {
		return "", err
	}
	// the cache dir rather than the runtime tmpfs keeps the mapped code evictable
	baseDir := filepath.Join(cacheDir, "dms", "qtruntime")
	dir, err := shellfs.Extract(sub, baseDir)
	if err != nil {
		return "", err
	}
	// dlopen maps the whole file, so a running older shell keeps its copy after the unlink
	shellfs.Prune(baseDir, dir)
	os.RemoveAll(filepath.Join(cacheDir, "dms", "qtbase"))
	return filepath.Join(dir, qtruntime.Soname), nil
}

// Resolve returns the runtime library this binary would run the UI with.
func Resolve() (string, error) {
	return qtruntime.Locate(Extract)
}
