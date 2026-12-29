package depthscape

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
	"unicode"

	"github.com/duxlabs-dev/dux-shell/core/internal/server/pubsub"
)

const (
	analyzeTimeout      = 30 * time.Minute
	probeTimeout        = 1500 * time.Millisecond
	defaultSpatialModel = "isnet-anime"
	maxOutputBytes      = 1024 * 1024
)

type AnalyzeRequest struct {
	Output       string  `json:"output"`
	Wallpaper    string  `json:"wallpaper"`
	Threshold    float64 `json:"threshold"`
	Feather      float64 `json:"feather"`
	Model        string  `json:"model"`
	Spatial      bool    `json:"spatial"`
	SpatialModel string  `json:"spatialModel"`
	MaxDimension int     `json:"maxDimension,omitempty"`
}

type OutputState struct {
	Request AnalyzeRequest  `json:"request"`
	Status  string          `json:"status"`
	Result  json.RawMessage `json:"result,omitempty"`
	Error   string          `json:"error,omitempty"`
	gen     uint64
}

type State struct {
	Outputs map[string]OutputState `json:"outputs"`
}

type EngineInfo struct {
	Path             string
	SpatialSupported bool
}

type RunnerFn func(ctx context.Context, req AnalyzeRequest) (json.RawMessage, error)
type CommandFn func(ctx context.Context, args []string) (json.RawMessage, error)

type auxJob struct {
	args []string
	done chan auxResult
}

type auxResult struct {
	data json.RawMessage
	err  error
}

type Manager struct {
	runner        RunnerFn
	commandRunner CommandFn
	broker        pubsub.Broker[State]

	mu           sync.Mutex
	closed       bool
	state        State
	pending      map[string]AnalyzeRequest
	order        []string
	generation   uint64
	activeOutput string
	activeCancel context.CancelFunc
	workWake     chan struct{}
	workerDone   chan struct{}

	auxMu     sync.Mutex
	auxClosed bool
	auxQueue  []auxJob
	auxWake   chan struct{}
	auxDone   chan struct{}
}

func NewManager(runner RunnerFn, commandRunner CommandFn) *Manager {
	if runner == nil {
		runner = defaultRunAnalyze
	}
	if commandRunner == nil {
		commandRunner = defaultRunCommand
	}
	m := &Manager{
		runner:        runner,
		commandRunner: commandRunner,
		state:         State{Outputs: make(map[string]OutputState)},
		pending:       make(map[string]AnalyzeRequest),
		workWake:      make(chan struct{}, 1),
		workerDone:    make(chan struct{}),
		auxWake:       make(chan struct{}, 1),
		auxDone:       make(chan struct{}),
	}
	go m.workerLoop()
	go m.auxLoop()
	return m
}

func (m *Manager) Close() {
	m.mu.Lock()
	if !m.closed {
		m.closed = true
		if m.activeCancel != nil {
			m.activeCancel()
		}
	}
	m.mu.Unlock()
	signalWake(m.workWake)

	m.auxMu.Lock()
	m.auxClosed = true
	for _, job := range m.auxQueue {
		job.done <- auxResult{err: errors.New("depthscape manager stopped")}
	}
	m.auxQueue = nil
	m.auxMu.Unlock()
	signalWake(m.auxWake)

	<-m.workerDone
	<-m.auxDone
	m.broker.Close()
}

func (m *Manager) Subscribe(id string) chan State {
	return m.broker.Subscribe(id)
}

func (m *Manager) Unsubscribe(id string, ch <-chan State) {
	m.broker.Unsubscribe(id, ch)
}

func (m *Manager) GetState() State {
	m.mu.Lock()
	defer m.mu.Unlock()
	return cloneState(m.state)
}

func (m *Manager) EngineAvailable() bool {
	_, err := ResolveEngine()
	return err == nil
}

func (m *Manager) SpatialAvailable() bool {
	info, err := ResolveEngine()
	return err == nil && info.SpatialSupported
}

func (m *Manager) Submit(req AnalyzeRequest) error {
	if req.Model == "" {
		req.Model = "small"
	}
	if req.SpatialModel == "" {
		req.SpatialModel = defaultSpatialModel
	}
	if err := validateRequest(req); err != nil {
		return err
	}

	m.mu.Lock()
	if m.closed {
		m.mu.Unlock()
		return errors.New("depthscape manager stopped")
	}
	if _, exists := m.pending[req.Output]; !exists {
		m.order = append(m.order, req.Output)
	}
	m.pending[req.Output] = req
	m.generation++
	m.state.Outputs[req.Output] = OutputState{
		Request: req,
		Status:  "pending",
		gen:     m.generation,
	}
	if m.activeOutput == req.Output && m.activeCancel != nil {
		m.activeCancel()
	}
	snapshot := cloneState(m.state)
	m.mu.Unlock()

	signalWake(m.workWake)
	m.broker.PublishLatest(snapshot)
	return nil
}

func (m *Manager) Cancel(output string) {
	m.mu.Lock()
	_, hadPending := m.pending[output]
	delete(m.pending, output)
	for i, k := range m.order {
		if k == output {
			m.order = append(m.order[:i], m.order[i+1:]...)
			break
		}
	}
	hadActive := false
	if m.activeOutput == output && m.activeCancel != nil {
		m.activeCancel()
		hadActive = true
	}
	_, hadState := m.state.Outputs[output]
	delete(m.state.Outputs, output)
	snapshot := cloneState(m.state)
	m.mu.Unlock()

	if hadPending || hadActive || hadState {
		m.broker.PublishLatest(snapshot)
	}
}

func (m *Manager) RunCommand(ctx context.Context, args []string) (json.RawMessage, error) {
	job := auxJob{
		args: append([]string(nil), args...),
		done: make(chan auxResult, 1),
	}
	m.auxMu.Lock()
	if m.auxClosed {
		m.auxMu.Unlock()
		return nil, errors.New("depthscape manager stopped")
	}
	m.auxQueue = append(m.auxQueue, job)
	m.auxMu.Unlock()
	signalWake(m.auxWake)

	select {
	case res := <-job.done:
		return res.data, res.err
	case <-ctx.Done():
		return nil, ctx.Err()
	}
}

func (m *Manager) workerLoop() {
	defer close(m.workerDone)
	for {
		m.mu.Lock()
		for !m.closed && len(m.order) == 0 {
			m.mu.Unlock()
			<-m.workWake
			m.mu.Lock()
		}
		if m.closed {
			m.mu.Unlock()
			return
		}
		output := m.order[0]
		m.order = m.order[1:]
		req, ok := m.pending[output]
		delete(m.pending, output)
		if !ok {
			m.mu.Unlock()
			continue
		}
		row, exists := m.state.Outputs[output]
		if !exists {
			m.mu.Unlock()
			continue
		}
		gen := row.gen
		row.Status = "processing"
		m.state.Outputs[output] = row
		ctx, cancel := context.WithTimeout(context.Background(), analyzeTimeout)
		m.activeOutput = output
		m.activeCancel = cancel
		snapProcessing := cloneState(m.state)
		m.mu.Unlock()

		m.broker.PublishLatest(snapProcessing)

		res, err := m.runner(ctx, req)
		cancel()

		m.mu.Lock()
		m.activeOutput = ""
		m.activeCancel = nil
		var snapDone *State
		if cur, ok := m.state.Outputs[output]; ok && cur.gen == gen {
			if err == nil {
				cur.Status = "ready"
				cur.Result = res
				cur.Error = ""
			} else {
				cur.Status = "error"
				cur.Result = nil
				cur.Error = err.Error()
			}
			m.state.Outputs[output] = cur
			s := cloneState(m.state)
			snapDone = &s
		}
		m.mu.Unlock()

		if snapDone != nil {
			m.broker.PublishLatest(*snapDone)
		}
	}
}

func (m *Manager) auxLoop() {
	defer close(m.auxDone)
	for {
		m.auxMu.Lock()
		for !m.auxClosed && len(m.auxQueue) == 0 {
			m.auxMu.Unlock()
			<-m.auxWake
			m.auxMu.Lock()
		}
		if m.auxClosed {
			m.auxMu.Unlock()
			return
		}
		job := m.auxQueue[0]
		m.auxQueue = m.auxQueue[1:]
		m.auxMu.Unlock()

		ctx, cancel := context.WithTimeout(context.Background(), analyzeTimeout)
		res, err := m.commandRunner(ctx, job.args)
		cancel()
		job.done <- auxResult{data: res, err: err}
	}
}

func signalWake(ch chan struct{}) {
	select {
	case ch <- struct{}{}:
	default:
	}
}

func cloneState(st State) State {
	out := State{Outputs: make(map[string]OutputState, len(st.Outputs))}
	for k, v := range st.Outputs {
		if v.Result != nil {
			v.Result = append(json.RawMessage(nil), v.Result...)
		}
		out.Outputs[k] = v
	}
	return out
}

func IsValidModelName(model string) bool {
	if model == "" || len(model) > 64 {
		return false
	}
	for i, r := range model {
		if i == 0 && !unicode.IsLetter(r) && !unicode.IsDigit(r) {
			return false
		}
		if !unicode.IsLetter(r) && !unicode.IsDigit(r) && r != '_' && r != '-' {
			return false
		}
	}
	return true
}

func isValidSpatialModel(model string) bool {
	switch model {
	case "isnet", "isnet-anime", "spatial-isnet", "spatial-isnet-anime", "birefnet-lite", "birefnet":
		return true
	default:
		return false
	}
}

func validateRequest(req AnalyzeRequest) error {
	if req.Output == "" || len(req.Output) > 256 {
		return errors.New("invalid output")
	}
	if req.Wallpaper == "" || req.Wallpaper[0] != '/' {
		return errors.New("wallpaper must be an absolute path")
	}
	info, err := os.Stat(req.Wallpaper)
	if err != nil || !info.Mode().IsRegular() {
		return errors.New("wallpaper is not a readable file")
	}
	if !IsValidModelName(req.Model) {
		return errors.New("invalid model")
	}
	if req.Spatial && !isValidSpatialModel(req.SpatialModel) {
		return errors.New("invalid spatial model")
	}
	if math.IsNaN(req.Threshold) || math.IsInf(req.Threshold, 0) || req.Threshold < 0 || req.Threshold > 1 {
		return errors.New("threshold must be between 0 and 1")
	}
	if math.IsNaN(req.Feather) || math.IsInf(req.Feather, 0) || req.Feather < 0 || req.Feather > 0.5 {
		return errors.New("feather must be between 0 and 0.5")
	}
	if req.MaxDimension < 0 {
		return errors.New("maxDimension must be non-negative")
	}
	return nil
}

func EngineCandidates(dataHome, configHome, homeDir string, pathLookup func(string) string) []string {
	var out []string
	pushUnique := func(p string) {
		if p == "" {
			return
		}
		for _, existing := range out {
			if existing == p {
				return
			}
		}
		out = append(out, p)
	}
	if dataHome != "" {
		pushUnique(filepath.Join(dataHome, "dms", "depthscape", "bin", "depthscape-engine"))
	}
	if pathLookup != nil {
		pushUnique(pathLookup("depthscape-engine"))
	}
	if homeDir != "" {
		repoDir := filepath.Join(homeDir, "Downloads", "github", "depthscape")
		pushUnique(filepath.Join(repoDir, "bin", "depthscape-engine"))
		pushUnique(filepath.Join(repoDir, "engine", "target", "release", "depthscape-engine"))
		pushUnique(filepath.Join(repoDir, "engine", "target", "debug", "depthscape-engine"))
	}
	if configHome != "" {
		pluginDir := filepath.Join(configHome, "dms", "plugins", "depthscape")
		pushUnique(filepath.Join(pluginDir, "bin", "depthscape-engine"))
		pushUnique(filepath.Join(pluginDir, "engine", "target", "release", "depthscape-engine"))
		pushUnique(filepath.Join(pluginDir, "engine", "target", "debug", "depthscape-engine"))
	}
	return out
}

func isExecutableFile(p string) bool {
	if p == "" {
		return false
	}
	info, err := os.Stat(p)
	if err != nil || !info.Mode().IsRegular() {
		return false
	}
	return info.Mode()&0o111 != 0
}

func ResolveEngine() (EngineInfo, error) {
	if override := os.Getenv("DEPTHSCAPE_ENGINE"); override != "" {
		if !isExecutableFile(override) {
			return EngineInfo{}, fmt.Errorf("DEPTHSCAPE_ENGINE is not an executable file: %s", override)
		}
		return EngineInfo{Path: override, SpatialSupported: probeEngineSpatialFlag(override)}, nil
	}
	homeDir, _ := os.UserHomeDir()
	dataHome := os.Getenv("XDG_DATA_HOME")
	if dataHome == "" && homeDir != "" {
		dataHome = filepath.Join(homeDir, ".local", "share")
	}
	configHome := os.Getenv("XDG_CONFIG_HOME")
	if configHome == "" && homeDir != "" {
		configHome = filepath.Join(homeDir, ".config")
	}
	candidates := EngineCandidates(dataHome, configHome, homeDir, func(name string) string {
		p, err := exec.LookPath(name)
		if err != nil {
			return ""
		}
		return p
	})

	var fallback *EngineInfo
	for _, candidate := range candidates {
		if !isExecutableFile(candidate) {
			continue
		}
		spatial := probeEngineSpatialFlag(candidate)
		info := EngineInfo{Path: candidate, SpatialSupported: spatial}
		if spatial {
			return info, nil
		}
		if fallback == nil {
			fallback = &info
		}
	}
	if fallback != nil {
		return *fallback, nil
	}
	return EngineInfo{}, errors.New("depthscape-engine not found")
}

func probeEngineSpatialFlag(exe string) bool {
	if helper := os.Getenv("DEPTHSCAPE_SPATIAL_HELPER"); helper != "" {
		return isExecutableFile(helper)
	}
	if isExecutableFile(filepath.Join(filepath.Dir(exe), "depthscape-spatial-assets")) {
		return true
	}
	ctx, cancel := context.WithTimeout(context.Background(), probeTimeout)
	defer cancel()
	out, _ := exec.CommandContext(ctx, exe, "analyze", "--help").CombinedOutput()
	return bytes.Contains(out, []byte("--spatial"))
}

func runSubprocess(ctx context.Context, exe string, args []string) ([]byte, error) {
	cmd := exec.CommandContext(ctx, exe, args...)
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	cmd.Cancel = func() error {
		if cmd.Process != nil {
			return syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL)
		}
		return nil
	}
	var stdout, stderr bytes.Buffer
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	err := cmd.Run()
	if ctx.Err() == context.Canceled {
		return nil, errors.New("canceled")
	}
	if ctx.Err() == context.DeadlineExceeded {
		return nil, errors.New("depthscape engine timed out")
	}
	if stdout.Len() > maxOutputBytes {
		return nil, errors.New("engine output exceeds limit")
	}
	if err != nil {
		msg := strings.TrimSpace(stderr.String())
		if msg != "" {
			return nil, errors.New("depthscape engine: " + msg)
		}
		return nil, fmt.Errorf("depthscape engine failed: %w", err)
	}
	return bytes.TrimSpace(stdout.Bytes()), nil
}

func defaultRunAnalyze(ctx context.Context, req AnalyzeRequest) (json.RawMessage, error) {
	engine, err := ResolveEngine()
	if err != nil {
		return nil, fmt.Errorf("depthscape engine unavailable: %w", err)
	}
	if req.Spatial && !engine.SpatialSupported {
		return nil, errors.New("selected depthscape-engine does not support --spatial")
	}
	args := []string{
		"analyze",
		"--wallpaper", req.Wallpaper,
		"--threshold", strconv.FormatFloat(req.Threshold, 'g', -1, 64),
		"--feather", strconv.FormatFloat(req.Feather, 'g', -1, 64),
		"--model", req.Model,
	}
	if req.Spatial {
		args = append(args, "--spatial", "--spatial-model", req.SpatialModel)
	}
	if req.MaxDimension > 0 {
		args = append(args, "--max-dimension", strconv.Itoa(req.MaxDimension))
	}
	raw, err := runSubprocess(ctx, engine.Path, args)
	if err != nil {
		return nil, err
	}
	var parsed map[string]any
	if err := json.Unmarshal(raw, &parsed); err != nil {
		return nil, errors.New("depthscape engine returned invalid JSON")
	}
	maskPath, _ := parsed["maskPath"].(string)
	if maskPath == "" {
		return nil, errors.New("depthscape engine returned no mask")
	}
	return json.RawMessage(raw), nil
}

func defaultRunCommand(ctx context.Context, args []string) (json.RawMessage, error) {
	engine, err := ResolveEngine()
	if err != nil {
		return nil, fmt.Errorf("depthscape engine unavailable: %w", err)
	}
	raw, err := runSubprocess(ctx, engine.Path, args)
	if err != nil {
		return nil, err
	}
	if !json.Valid(raw) {
		return nil, errors.New("depthscape engine returned invalid JSON")
	}
	return json.RawMessage(raw), nil
}
