package depthscape

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"strings"
	"syscall"
	"time"
)

type boundedBuffer struct {
	bytes.Buffer
	max int
}

func (b *boundedBuffer) Write(data []byte) (int, error) {
	if len(data) > b.max-b.Len() {
		return 0, errors.New("engine output exceeds limit")
	}
	return b.Buffer.Write(data)
}

func execute(ctx context.Context, engine string, args []string) (json.RawMessage, error) {
	cmd := exec.CommandContext(ctx, engine, args...)
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	cmd.Cancel = func() error {
		if cmd.Process == nil {
			return os.ErrProcessDone
		}
		return syscall.Kill(-cmd.Process.Pid, syscall.SIGKILL)
	}
	cmd.WaitDelay = time.Second
	stdout := &boundedBuffer{max: 1024 * 1024}
	stderr := &boundedBuffer{max: 16 * 1024}
	cmd.Stdout, cmd.Stderr = stdout, stderr
	if err := cmd.Run(); err != nil {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		message := strings.TrimSpace(stderr.String())
		if message != "" {
			return nil, fmt.Errorf("depthscape engine: %s", message)
		}
		return nil, fmt.Errorf("depthscape engine: %w", err)
	}
	raw := bytes.TrimSpace(stdout.Bytes())
	var response map[string]json.RawMessage
	if err := json.Unmarshal(raw, &response); err != nil || response == nil {
		return nil, errors.New("depthscape engine returned invalid JSON")
	}
	var mask string
	if json.Unmarshal(response["maskPath"], &mask) != nil || mask == "" {
		return nil, errors.New("depthscape engine returned no mask")
	}
	return append(json.RawMessage(nil), raw...), nil
}
