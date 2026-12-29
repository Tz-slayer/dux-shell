package depthscape

import (
	"context"
	"fmt"

	"github.com/duxlabs-dev/dux-go/ipc"
	"github.com/duxlabs-dev/dux-go/ipc/params"
)

func HandleRequest(ctx context.Context, conn *ipc.ConnWriter, req ipc.Request, manager *Manager) {
	if manager == nil {
		conn.RespondError(req.ID, "depthscape manager not initialized")
		return
	}

	switch req.Method {
	case "depthscape.getState":
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.cancel":
		output := params.StringOpt(req.Params, "output", "")
		manager.Cancel(output)
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.analyze":
		analyzeReq := AnalyzeRequest{
			Output:       params.StringOpt(req.Params, "output", ""),
			Wallpaper:    params.StringOpt(req.Params, "wallpaper", ""),
			Threshold:    floatOpt(req.Params, "threshold", 0.3),
			Feather:      floatOpt(req.Params, "feather", 0.08),
			Model:        params.StringOpt(req.Params, "model", "small"),
			Spatial:      params.BoolOpt(req.Params, "spatial", false),
			SpatialModel: params.StringOpt(req.Params, "spatialModel", defaultSpatialModel),
			MaxDimension: params.IntOpt(req.Params, "maxDimension", 0),
		}
		if err := manager.Submit(analyzeReq); err != nil {
			conn.RespondError(req.ID, err.Error())
			return
		}
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.status":
		model := params.StringOpt(req.Params, "model", "small")
		if !IsValidModelName(model) {
			conn.RespondError(req.ID, "invalid model")
			return
		}
		go runAsyncCommand(ctx, conn, req, manager, []string{"status", "--model", model})
	case "depthscape.setup":
		model := params.StringOpt(req.Params, "model", "small")
		if !IsValidModelName(model) {
			conn.RespondError(req.ID, "invalid model")
			return
		}
		args := []string{"setup", "--model", model}
		if params.BoolOpt(req.Params, "force", false) {
			args = append(args, "--force")
		}
		go runAsyncCommand(ctx, conn, req, manager, args)
	default:
		conn.RespondError(req.ID, fmt.Sprintf("unknown method: %s", req.Method))
	}
}

func runAsyncCommand(ctx context.Context, conn *ipc.ConnWriter, req ipc.Request, manager *Manager, args []string) {
	res, err := manager.RunCommand(ctx, args)
	if err != nil {
		conn.RespondError(req.ID, err.Error())
		return
	}
	conn.Respond(req.ID, res)
}

func floatOpt(p map[string]any, key string, fallback float64) float64 {
	if p == nil {
		return fallback
	}
	switch v := p[key].(type) {
	case float64:
		return v
	case float32:
		return float64(v)
	case int:
		return float64(v)
	case int64:
		return float64(v)
	default:
		return fallback
	}
}
