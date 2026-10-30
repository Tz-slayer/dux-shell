package depthscape

import (
	"errors"
	"os"
	"path/filepath"
	"slices"
	"testing"
)

func TestResolveEngineHonoursOverride(t *testing.T) {
	engine := filepath.Join(t.TempDir(), "depthscape-engine")
	if err := os.WriteFile(engine, []byte("#!/bin/sh\n"), 0700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("DEPTHSCAPE_ENGINE", engine)

	resolved, err := resolveEngine()
	if err != nil {
		t.Fatal(err)
	}
	if resolved != engine {
		t.Fatalf("resolved = %q, want %q", resolved, engine)
	}
	if !EngineAvailable() {
		t.Fatal("engine should be reported as available")
	}
}

func TestResolveEngineRejectsNonExecutableOverride(t *testing.T) {
	engine := filepath.Join(t.TempDir(), "depthscape-engine")
	if err := os.WriteFile(engine, []byte("not executable"), 0600); err != nil {
		t.Fatal(err)
	}
	t.Setenv("DEPTHSCAPE_ENGINE", engine)

	if _, err := resolveEngine(); err == nil {
		t.Fatal("expected a resolution error")
	}
	if EngineAvailable() {
		t.Fatal("engine should not be reported as available")
	}
}

func TestSpatialAvailabilityFollowsTheHelper(t *testing.T) {
	engine := filepath.Join(t.TempDir(), "depthscape-engine")
	helper := filepath.Join(t.TempDir(), "depthscape-spatial-assets")
	for _, path := range []string{engine, helper} {
		if err := os.WriteFile(path, []byte("#!/bin/sh\n"), 0700); err != nil {
			t.Fatal(err)
		}
	}
	t.Setenv("DEPTHSCAPE_ENGINE", engine)

	t.Setenv("DEPTHSCAPE_SPATIAL_HELPER", helper)
	if !SpatialAvailable() {
		t.Fatal("spatial should be available with an executable helper")
	}

	missing := filepath.Join(t.TempDir(), "depthscape-spatial-assets")
	t.Setenv("DEPTHSCAPE_SPATIAL_HELPER", missing)
	if SpatialAvailable() {
		t.Fatal("spatial must be unavailable without the helper")
	}
}

func TestEngineCandidatesPreferNativeLayout(t *testing.T) {
	candidates := engineCandidates("/data", "/config", func(name string) (string, error) {
		return "/usr/bin/" + name, nil
	})
	want := []string{
		"/data/dms/depthscape/bin/depthscape-engine",
		"/usr/bin/depthscape-engine",
		"/config/dms/plugins/depthscape/engine/target/release/depthscape-engine",
		"/config/dms/plugins/depthscape/engine/target/debug/depthscape-engine",
	}
	if !slices.Equal(candidates, want) {
		t.Fatalf("candidates = %v, want %v", candidates, want)
	}
}

func TestEngineCandidatesSkipMissingLocations(t *testing.T) {
	candidates := engineCandidates("", "", func(string) (string, error) {
		return "", errors.New("not found")
	})
	if len(candidates) != 0 {
		t.Fatalf("candidates = %v, want none", candidates)
	}
}
