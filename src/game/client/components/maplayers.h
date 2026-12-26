/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MAPLAYERS_H
#define GAME_CLIENT_COMPONENTS_MAPLAYERS_H

#include <game/client/component.h>
#include <game/client/components/envelope_state.h>
#include <game/map/map_renderer.h>

#include <string>
#include <vector>

class CCamera;
class CLayers;
class CMapImages;
class ColorRGBA;

class CMapLayers : public CComponent
{
	friend class CScriptRunner; // TClient

	friend class CBackground;
	friend class CMenuBackground;

	CLayers *m_pLayers;
	CMapImages *m_pImages;
	ERenderType m_Type;

public:
	bool m_OnlineOnly;
	CMapLayers(ERenderType Type, bool OnlineOnly = true);
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnRender() override;
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;

	virtual CCamera *GetCurCamera();

	CEnvelopeState &EnvEvaluator() { return m_EnvEvaluator; }
	void SetEntitiesQuadLayers(const std::vector<std::string> &vLayerNames) { m_MapRenderer.SetEntitiesQuadLayers(vLayerNames); } // EClient
	int NumRenderedGroups() const { return m_MapRenderer.NumGroups(); }

protected:
	void RenderLayers(const FCallbackMapRendererGroup &CallbackGroup);

private:
	CRenderLayerParams m_Params;
	CMapRenderer m_MapRenderer;
	CEnvelopeState m_EnvEvaluator;
};

#endif
