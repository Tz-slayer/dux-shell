package depthscape

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"sync"
	"time"
)

// Request describes the wallpaper and the depth parameters for one output.
type Request struct {
	Output    string  `json:"output"`
	Wallpaper string  `json:"wallpaper"`
	Threshold float64 `json:"threshold"`
	Feather   float64 `json:"feather"`
	Model     string  `json:"model"`
	Spatial   bool    `json:"spatial"`
}

type OutputState struct {
	Request    Request         `json:"request"`
	Status     string          `json:"status"`
	Result     json.RawMessage `json:"result,omitempty"`
	Error      string          `json:"error,omitempty"`
	generation uint64
}

type State struct {
	Outputs map[string]OutputState `json:"outputs"`
}
type runner func(context.Context, Request) (json.RawMessage, error)

type Manager struct {
	mu           sync.Mutex
	outputs      map[string]OutputState
	pending      map[string]Request
	order        []string
	generation   uint64
	cancel       context.CancelFunc
	activeOutput string
	closed       bool
	wake         chan struct{}
	done         chan struct{}
	stopped      chan struct{}
	subscribers  map[chan State]struct{}
	run          runner
}

func NewManager() *Manager { return newManager(runEngine) }
func newManager(run runner) *Manager {
	m := &Manager{outputs: map[string]OutputState{}, pending: map[string]Request{}, wake: make(chan struct{}, 1), done: make(chan struct{}), stopped: make(chan struct{}), subscribers: map[chan State]struct{}{}, run: run}
	go m.loop()
	return m
}

var modelName = regexp.MustCompile(`^[a-zA-Z0-9][a-zA-Z0-9_-]{0,63}$`)

func validate(req Request) error {
	if req.Output == "" || len(req.Output) > 256 {
		return errors.New("invalid output")
	}
	if !filepath.IsAbs(req.Wallpaper) {
		return errors.New("wallpaper must be an absolute path")
	}
	info, err := os.Stat(req.Wallpaper)
	if err != nil || !info.Mode().IsRegular() {
		return errors.New("wallpaper is not a readable file")
	}
	if !modelName.MatchString(req.Model) {
		return errors.New("invalid model")
	}
	if math.IsNaN(req.Threshold) || math.IsInf(req.Threshold, 0) || req.Threshold < 0 || req.Threshold > 1 {
		return errors.New("threshold must be between 0 and 1")
	}
	if math.IsNaN(req.Feather) || math.IsInf(req.Feather, 0) || req.Feather < 0 || req.Feather > 0.5 {
		return errors.New("feather must be between 0 and 0.5")
	}
	return nil
}

// Submit replaces an older pending or active request for the same output.
func (m *Manager) Submit(req Request) error {
	if err := validate(req); err != nil {
		return err
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.closed {
		return errors.New("depthscape manager is closed")
	}
	if _, ok := m.outputs[req.Output]; !ok && len(m.outputs) >= 32 {
		return errors.New("too many depthscape outputs")
	}
	if current, ok := m.outputs[req.Output]; ok && current.Request == req && (current.Status == "pending" || current.Status == "processing") {
		return nil
	}
	if _, ok := m.pending[req.Output]; !ok {
		m.order = append(m.order, req.Output)
	}
	m.pending[req.Output] = req
	m.generation++
	m.outputs[req.Output] = OutputState{Request: req, Status: "pending", generation: m.generation}
	if m.activeOutput == req.Output && m.cancel != nil {
		m.cancel()
	}
	m.notifyLocked()
	select {
	case m.wake <- struct{}{}:
	default:
	}
	return nil
}

func (m *Manager) Cancel(output string) {
	m.mu.Lock()
	defer m.mu.Unlock()
	delete(m.pending, output)
	for i, name := range m.order {
		if name == output {
			m.order = append(m.order[:i], m.order[i+1:]...)
			break
		}
	}
	if m.activeOutput == output && m.cancel != nil {
		m.cancel()
	}
	delete(m.outputs, output)
	m.notifyLocked()
}

func (m *Manager) snapshotLocked() State {
	outputs := make(map[string]OutputState, len(m.outputs))
	for key, value := range m.outputs {
		value.Result = append(json.RawMessage(nil), value.Result...)
		outputs[key] = value
	}
	return State{Outputs: outputs}
}
func (m *Manager) GetState() State { m.mu.Lock(); defer m.mu.Unlock(); return m.snapshotLocked() }
func (m *Manager) Subscribe() chan State {
	m.mu.Lock()
	defer m.mu.Unlock()
	ch := make(chan State, 1)
	if m.closed {
		close(ch)
		return ch
	}
	m.subscribers[ch] = struct{}{}
	ch <- m.snapshotLocked()
	return ch
}
func (m *Manager) Unsubscribe(ch chan State) {
	m.mu.Lock()
	defer m.mu.Unlock()
	if _, ok := m.subscribers[ch]; ok {
		delete(m.subscribers, ch)
		close(ch)
	}
}
func (m *Manager) notifyLocked() {
	state := m.snapshotLocked()
	for ch := range m.subscribers {
		select {
		case ch <- state:
		default:
			select {
			case <-ch:
			default:
			}
			select {
			case ch <- state:
			default:
			}
		}
	}
}
func (m *Manager) Close() {
	m.mu.Lock()
	if !m.closed {
		m.closed = true
		if m.cancel != nil {
			m.cancel()
		}
		close(m.done)
	}
	m.mu.Unlock()
	<-m.stopped
	m.mu.Lock()
	for ch := range m.subscribers {
		delete(m.subscribers, ch)
		close(ch)
	}
	m.mu.Unlock()
}

func (m *Manager) loop() {
	defer close(m.stopped)
	for {
		select {
		case <-m.done:
			return
		case <-m.wake:
		}
		for {
			m.mu.Lock()
			if m.closed || len(m.order) == 0 {
				m.mu.Unlock()
				break
			}
			output := m.order[0]
			m.order = m.order[1:]
			req, ok := m.pending[output]
			delete(m.pending, output)
			if !ok {
				m.mu.Unlock()
				continue
			}
			state := m.outputs[output]
			gen := state.generation
			state.Status = "processing"
			m.outputs[output] = state
			ctx, cancel := context.WithTimeout(context.Background(), 30*time.Minute)
			m.cancel, m.activeOutput = cancel, output
			m.notifyLocked()
			m.mu.Unlock()
			result, err := m.run(ctx, req)
			cancel()
			m.mu.Lock()
			m.cancel, m.activeOutput = nil, ""
			state, ok = m.outputs[output]
			if ok && state.generation == gen {
				if err != nil {
					state.Status = "error"
					state.Error = err.Error()
				} else {
					state.Status = "ready"
					state.Result = result
				}
				m.outputs[output] = state
				m.notifyLocked()
			}
			m.mu.Unlock()
		}
	}
}

func resolveEngine() (string, error) {
	if path := os.Getenv("DEPTHSCAPE_ENGINE"); path != "" {
		return path, nil
	}
	if config, err := os.UserConfigDir(); err == nil {
		for _, build := range []string{"release", "debug"} {
			path := filepath.Join(config, "dms", "plugins", "depthscape", "engine", "target", build, "depthscape-engine")
			if info, err := os.Stat(path); err == nil && info.Mode().IsRegular() && info.Mode()&0111 != 0 {
				return path, nil
			}
		}
	}
	return exec.LookPath("depthscape-engine")
}

func runEngine(ctx context.Context, req Request) (json.RawMessage, error) {
	engine, err := resolveEngine()
	if err != nil {
		return nil, fmt.Errorf("depthscape engine unavailable: %w", err)
	}
	args := []string{"analyze", "--wallpaper", req.Wallpaper, "--threshold", strconv.FormatFloat(req.Threshold, 'f', -1, 64), "--feather", strconv.FormatFloat(req.Feather, 'f', -1, 64), "--model", req.Model}
	if req.Spatial {
		args = append(args, "--spatial")
	}
	return execute(ctx, engine, args)
}
