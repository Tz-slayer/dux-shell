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
	case "depthscape.analyze":
		request := Request{Output: params.StringOpt(req.Params, "output", ""), Wallpaper: params.StringOpt(req.Params, "wallpaper", ""), Threshold: params.FloatOpt(req.Params, "threshold", 0.3), Feather: params.FloatOpt(req.Params, "feather", 0.08), Model: params.StringOpt(req.Params, "model", "small"), Spatial: params.BoolOpt(req.Params, "spatial", false), SpatialModel: params.StringOpt(req.Params, "spatialModel", defaultSpatialModel)}
		if err := manager.Submit(request); err != nil {
			conn.RespondError(req.ID, err.Error())
			return
		}
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.cancel":
		manager.Cancel(params.StringOpt(req.Params, "output", ""))
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.getState":
		conn.Respond(req.ID, manager.GetState())
	case "depthscape.subscribe":
		ch := manager.Subscribe()
		defer manager.Unsubscribe(ch)
		first := true
		for {
			select {
			case <-ctx.Done():
				return
			case state, ok := <-ch:
				if !ok {
					return
				}
				response := ipc.Response[State]{Result: &state}
				if first {
					response.ID = req.ID
					first = false
				}
				if err := conn.WriteResponse(response); err != nil {
					return
				}
			}
		}
	default:
		conn.RespondError(req.ID, fmt.Sprintf("unknown method: %s", req.Method))
	}
}
