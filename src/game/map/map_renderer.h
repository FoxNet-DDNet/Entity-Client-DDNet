#ifndef GAME_MAP_MAP_RENDERER_H
#define GAME_MAP_MAP_RENDERER_H

#include <engine/map.h>

#include <game/layers.h>
#include <game/map/render_component.h>
#include <game/map/render_layer.h>

#include <string>
#include <vector>

typedef std::function<void(int GroupId, int NumGroups, int LayerId, int NumLayers)> FCallbackMapRendererInit;
typedef std::function<void(int GroupId)> FCallbackMapRendererGroup;

class CMapRenderer : public CRenderComponent
{
public:
	CMapRenderer() = default;

	void Clear();
	void Load(ERenderType Type, CLayers *pLayers, IMapImages *pMapImages, const IEnvelopeEval *pEnvelopeEval, std::optional<FCallbackMapRendererInit> CallbackMapRendererInitOptional, bool TileAndQuadBuffering);
	// The callback is called before each group. It can draw something itself, but has to leave clipping disabled
	void Render(const CRenderLayerParams &Params, const FCallbackMapRendererGroup &CallbackGroup = nullptr);
	// EClient: names of the quad layers that stay visible in entities, has to be set again after loading
	void SetEntitiesQuadLayers(const std::vector<std::string> &vLayerNames);
	// Number of groups up to the last one that is rendered
	int NumGroups() const { return m_vpRenderLayers.empty() ? 0 : m_vpRenderLayers.back()->GetGroup() + 1; }

private:
	int GetLayerType(const CMapItemLayer *pLayer) const;

	std::vector<std::unique_ptr<CRenderLayer>> m_vpRenderLayers;
};

#endif
