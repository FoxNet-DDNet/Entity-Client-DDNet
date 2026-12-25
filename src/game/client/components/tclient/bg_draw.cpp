#include "bg_draw.h"

#include <base/color.h>
#include <base/io.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/external/spt.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/components/tclient/bg_draw_file.h>
#include <game/client/gameclient.h>

#include <algorithm>
#include <cmath>
#include <deque>

static constexpr int MAX_ITEMS_TO_LOAD = 65536;
static constexpr float AUTO_SAVE_INTERVAL = 60.0f;
// Rendering a quad container without buffer objects copies it into a fixed vertex array
// (CCommandBuffer::MAX_VERTICES, 6 vertices per quad), so stay well below that
static constexpr int MAX_QUADS_PER_CONTAINER = 4096;
// QuadsDrawFreeform writes before it checks for space, so stream in small chunks
static constexpr int MAX_QUADS_PER_STREAM = 256;
// Max angle covered by one segment of an arc
static constexpr float ARC_SEGMENT_ANGLE = pi / 8.0f;

static float Cross(vec2 A, vec2 B)
{
	return A.x * B.y - A.y * B.x;
}

static bool SegmentsIntersect(vec2 A, vec2 B, vec2 C, vec2 D)
{
	const vec2 R = B - A;
	const vec2 S = D - C;
	const float Denom = Cross(R, S);
	if(Denom == 0.0f)
		return false;
	const vec2 Ac = C - A;
	const float T = Cross(Ac, S) / Denom;
	const float U = Cross(Ac, R) / Denom;
	return T >= 0.0f && T <= 1.0f && U >= 0.0f && U <= 1.0f;
}

static float PointSegmentDistance(vec2 P, vec2 A, vec2 B)
{
	vec2 Closest;
	if(!closest_point_on_line(A, B, P, Closest))
		return distance(P, A);
	return distance(P, Closest);
}

static float SegmentSegmentDistance(vec2 A, vec2 B, vec2 C, vec2 D)
{
	if(SegmentsIntersect(A, B, C, D))
		return 0.0f;
	return std::min(
		std::min(PointSegmentDistance(A, C, D), PointSegmentDistance(B, C, D)),
		std::min(PointSegmentDistance(C, A, B), PointSegmentDistance(D, A, B)));
}

class CBgDrawItem
{
private:
	IGraphics &m_Graphics;
	CBgDrawItemData m_Data;

	// Tessellated geometry, kept on the CPU only while the stroke is being drawn
	std::vector<IGraphics::CFreeformItem> m_vQuads;
	std::vector<ColorRGBA> m_vColors;
	// GPU geometry, built once when the stroke is finished
	std::vector<int> m_vQuadContainers;

	vec2 m_BoundsMin = vec2(0.0f, 0.0f);
	vec2 m_BoundsMax = vec2(0.0f, 0.0f);
	bool m_Active = true;

	void AddQuad(const IGraphics::CFreeformItem &Quad, ColorRGBA Color)
	{
		m_vQuads.push_back(Quad);
		m_vColors.push_back(Color);
	}

	void AddArc(vec2 Pos, float Angle1, float Angle2, float Radius, ColorRGBA Color)
	{
		const int Segments = std::max(1, (int)std::ceil(std::fabs(Angle2 - Angle1) / ARC_SEGMENT_ANGLE));
		const float SegmentAngle = (Angle2 - Angle1) / Segments;
		vec2 P1 = Pos + direction(Angle1) * Radius;
		for(int i = 1; i <= Segments; ++i)
		{
			const vec2 P2 = Pos + direction(Angle1 + (float)i * SegmentAngle) * Radius;
			AddQuad(IGraphics::CFreeformItem(P1.x, P1.y, P2.x, P2.y, Pos.x, Pos.y, Pos.x, Pos.y), Color);
			P1 = P2;
		}
	}

	struct STessellateState
	{
		CBgDrawItem *m_pItem;
		size_t m_Index;
	};

	static bool SptGetPoint(SPT_pt *pPt, void *pUser)
	{
		STessellateState &State = *(STessellateState *)pUser;
		const CBgDrawItemData &Data = State.m_pItem->m_Data;
		if(State.m_Index >= Data.size())
			return false;
		const CBgDrawItemDataPoint &Point = Data[State.m_Index++];
		pPt->pos = {Point.x, Point.y};
		pPt->w = Point.w;
		pPt->color = {Point.r, Point.g, Point.b, Point.a};
		return true;
	}

	static bool SptAddQuad(SPT_quad Quad, SPT_color Color, void *pUser)
	{
		STessellateState &State = *(STessellateState *)pUser;
		State.m_pItem->AddQuad(IGraphics::CFreeformItem(Quad.a.x, Quad.a.y, Quad.b.x, Quad.b.y, Quad.d.x, Quad.d.y, Quad.c.x, Quad.c.y),
			ColorRGBA(Color.r, Color.g, Color.b, Color.a));
		return true;
	}

	static bool SptAddArc(SPT_vec2 Pos, float Angle1, float Angle2, float Radius, SPT_color Color, void *pUser)
	{
		STessellateState &State = *(STessellateState *)pUser;
		State.m_pItem->AddArc(vec2(Pos.x, Pos.y), Angle1, Angle2, Radius, ColorRGBA(Color.r, Color.g, Color.b, Color.a));
		return true;
	}

	void Tessellate()
	{
		m_vQuads.clear();
		m_vColors.clear();
		STessellateState State = {this, 0};
		SPT_prims(SptGetPoint, SptAddQuad, SptAddArc, &State);
	}

	void ExtendBounds(const CBgDrawItemDataPoint &Point)
	{
		const vec2 Radius = vec2(Point.w, Point.w) / 2.0f;
		m_BoundsMin.x = std::min(m_BoundsMin.x, Point.x - Radius.x);
		m_BoundsMin.y = std::min(m_BoundsMin.y, Point.y - Radius.y);
		m_BoundsMax.x = std::max(m_BoundsMax.x, Point.x + Radius.x);
		m_BoundsMax.y = std::max(m_BoundsMax.y, Point.y + Radius.y);
	}

	// Calls Func(Offset, Count, Color) for each run of quads with the same color, at most MaxCount long
	template<typename F>
	void ForEachColorRun(int MaxCount, F &&Func) const
	{
		const int Num = (int)m_vQuads.size();
		int Start = 0;
		while(Start < Num)
		{
			int End = Start + 1;
			while(End < Num && End - Start < MaxCount && m_vColors[End] == m_vColors[Start])
				++End;
			Func(Start, End - Start, m_vColors[Start]);
			Start = End;
		}
	}

	void Upload()
	{
		int Container = -1;
		int ContainerQuads = 0;
		ForEachColorRun(MAX_QUADS_PER_CONTAINER, [&](int Offset, int Count, ColorRGBA Color) {
			if(Container == -1 || ContainerQuads + Count > MAX_QUADS_PER_CONTAINER)
			{
				if(Container != -1)
					m_Graphics.QuadContainerUpload(Container);
				Container = m_Graphics.CreateQuadContainer(false);
				m_vQuadContainers.push_back(Container);
				ContainerQuads = 0;
			}
			m_Graphics.SetColor(Color);
			m_Graphics.QuadContainerAddQuads(Container, &m_vQuads[Offset], Count);
			ContainerQuads += Count;
		});
		if(Container != -1)
			m_Graphics.QuadContainerUpload(Container);
	}

public:
	float m_SecondsAge = 0.0f;
	bool m_Killed = false;

	CBgDrawItem(IGraphics &Graphics, const CBgDrawItemDataPoint &StartPoint) :
		m_Graphics(Graphics)
	{
		m_BoundsMin = m_BoundsMax = StartPoint.Pos();
		ExtendBounds(StartPoint);
		m_Data.push_back(StartPoint);
		Tessellate();
	}
	// Builds a finished item straight from loaded data
	CBgDrawItem(IGraphics &Graphics, CBgDrawItemData &&Data) :
		m_Graphics(Graphics), m_Data(std::move(Data))
	{
		dbg_assert(!m_Data.empty(), "Empty bg draw item");
		m_BoundsMin = m_BoundsMax = m_Data[0].Pos();
		for(const CBgDrawItemDataPoint &Point : m_Data)
			ExtendBounds(Point);
		Tessellate();
		Finish();
	}
	CBgDrawItem(const CBgDrawItem &) = delete;
	CBgDrawItem &operator=(const CBgDrawItem &) = delete;
	~CBgDrawItem()
	{
		for(int &Container : m_vQuadContainers)
			m_Graphics.DeleteQuadContainer(Container);
	}

	const CBgDrawItemData &Data() const { return m_Data; }
	bool IsActive() const { return m_Active; }
	bool IsFull() const { return m_Data.size() >= BG_DRAW_MAX_POINTS_PER_ITEM; }

	// Returns whether the stroke changed
	bool AddPoint(const CBgDrawItemDataPoint &Point)
	{
		if(!m_Active || IsFull())
			return false;
		const CBgDrawItemDataPoint &Last = m_Data.back();
		if(Last.x == Point.x && Last.y == Point.y)
			return false;
		// Merge tiny movements into the last point so slow strokes don't pile up points
		if(m_Data.size() >= 2 && distance(m_Data[m_Data.size() - 2].Pos(), Point.Pos()) < Point.w * 0.75f)
			m_Data.back() = Point;
		else
			m_Data.push_back(Point);
		ExtendBounds(Point);
		Tessellate();
		return true;
	}

	void Finish()
	{
		if(!m_Active)
			return;
		m_Active = false;
		Upload();
		m_vQuads.clear();
		m_vQuads.shrink_to_fit();
		m_vColors.clear();
		m_vColors.shrink_to_fit();
	}

	bool InView(const CScreenRect &Screen) const
	{
		return m_BoundsMin.x < Screen.m_BottomRight.x && m_BoundsMax.x > Screen.m_TopLeft.x &&
		       m_BoundsMin.y < Screen.m_BottomRight.y && m_BoundsMax.y > Screen.m_TopLeft.y;
	}

	// Whether the segment A-B, thickened by Radius, touches the stroke
	bool Intersects(vec2 A, vec2 B, float Radius) const
	{
		if(std::min(A.x, B.x) - Radius > m_BoundsMax.x || std::max(A.x, B.x) + Radius < m_BoundsMin.x ||
			std::min(A.y, B.y) - Radius > m_BoundsMax.y || std::max(A.y, B.y) + Radius < m_BoundsMin.y)
			return false;
		if(m_Data.size() == 1)
			return PointSegmentDistance(m_Data[0].Pos(), A, B) < Radius + m_Data[0].w / 2.0f;
		for(size_t i = 1; i < m_Data.size(); ++i)
		{
			const float Width = std::max(m_Data[i - 1].w, m_Data[i].w) / 2.0f;
			if(SegmentSegmentDistance(A, B, m_Data[i - 1].Pos(), m_Data[i].Pos()) < Radius + Width)
				return true;
		}
		return false;
	}

	void Render()
	{
		if(!m_Active)
		{
			for(int Container : m_vQuadContainers)
				m_Graphics.RenderQuadContainer(Container, -1);
			return;
		}
		if(m_vQuads.empty())
			return;
		m_Graphics.QuadsBegin();
		ForEachColorRun(MAX_QUADS_PER_STREAM, [&](int Offset, int Count, ColorRGBA Color) {
			m_Graphics.SetColor(Color);
			m_Graphics.QuadsDrawFreeform(&m_vQuads[Offset], Count);
		});
		m_Graphics.QuadsEnd();
	}
};

static void DoInput(CBgDraw &This, CBgDraw::InputMode Mode, int Value)
{
	CBgDraw::InputMode &Input = This.m_aInputData[g_Config.m_ClDummy];
	if(Value > 0)
		Input = Mode;
	else if(Input == Mode)
		Input = CBgDraw::InputMode::NONE;
}

void CBgDraw::ConBgDraw(IConsole::IResult *pResult, void *pUserData)
{
	DoInput(*(CBgDraw *)pUserData, InputMode::DRAW, pResult->GetInteger(0));
}

void CBgDraw::ConBgDrawErase(IConsole::IResult *pResult, void *pUserData)
{
	DoInput(*(CBgDraw *)pUserData, InputMode::ERASE, pResult->GetInteger(0));
}

void CBgDraw::ConBgDrawReset(IConsole::IResult *pResult, void *pUserData)
{
	CBgDraw *pThis = (CBgDraw *)pUserData;
	pThis->Reset();
}

void CBgDraw::ConBgDrawSave(IConsole::IResult *pResult, void *pUserData)
{
	CBgDraw *pThis = (CBgDraw *)pUserData;
	pThis->Save(pResult->GetString(0), true);
}

void CBgDraw::ConBgDrawLoad(IConsole::IResult *pResult, void *pUserData)
{
	CBgDraw *pThis = (CBgDraw *)pUserData;
	pThis->Load(pResult->GetString(0), true);
}

static IOHANDLE BgDrawOpenFile(CGameClient &This, const char *pFilename, int Flags)
{
	char aFilename[IO_MAX_PATH_LENGTH];
	if(pFilename && pFilename[0] != '\0')
	{
		if(str_endswith_nocase(pFilename, ".csv"))
			str_format(aFilename, sizeof(aFilename), "bgdraw/%s", pFilename);
		else
			str_format(aFilename, sizeof(aFilename), "bgdraw/%s.csv", pFilename);
	}
	else
	{
		SHA256_DIGEST Sha256 = This.Map()->Sha256();
		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(Sha256, aSha256, sizeof(aSha256));
		str_format(aFilename, sizeof(aFilename), "bgdraw/%s_%s.csv", This.Map()->BaseName(), aSha256);
	}
	dbg_assert(Flags == IOFLAG_WRITE || Flags == IOFLAG_READ, "Flags must be either read or write");
	if(Flags == IOFLAG_WRITE)
	{
		if(!This.Storage()->CreateFolder("bgdraw", IStorage::TYPE_SAVE))
			This.Echo("Failed to create bgdraw folder");
	}
	return This.Storage()->OpenFile(aFilename, Flags, IStorage::TYPE_SAVE);
}

bool CBgDraw::Save(const char *pFilename, bool Verbose)
{
	if(Verbose)
	{
		// Explicit save: may target any file, so always write
		if(m_vpItems.empty())
		{
			GameClient()->Echo("No items to write");
			return false;
		}
	}
	else if(!m_Dirty)
	{
		return false;
	}
	IOHANDLE Handle = BgDrawOpenFile(*GameClient(), pFilename, IOFLAG_WRITE);
	if(!Handle)
		return false;
	int Written = 0;
	bool Success = true;
	char aMsg[256];
	// Writing an empty file is intended: it keeps erased drawings from coming back on the next load
	for(const auto &pItem : m_vpItems)
	{
		if(!BgDrawFile::Write(Handle, pItem->Data()))
		{
			str_format(aMsg, sizeof(aMsg), "Writing item %d failed", Written);
			GameClient()->Echo(aMsg);
			Success = false;
			break;
		}
		Written += 1;
	}
	io_close(Handle);
	if(Success)
		m_Dirty = false;
	if(Verbose || !Success)
	{
		str_format(aMsg, sizeof(aMsg), "Written %d items", Written);
		GameClient()->Echo(aMsg);
	}
	return Success;
}

bool CBgDraw::Load(const char *pFilename, bool Verbose)
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return false;
	IOHANDLE Handle = BgDrawOpenFile(*GameClient(), pFilename, IOFLAG_READ);
	if(!Handle)
		return false;
	// Only the newest items fit, so only keep those
	const int MaxItems = g_Config.m_EcBgDrawMaxItems;
	std::deque<CBgDrawItemData> Queue;
	int ItemsRead = 0;
	CBgDrawItemData Data;
	while(ItemsRead < MAX_ITEMS_TO_LOAD && BgDrawFile::Read(Handle, Data))
	{
		ItemsRead += 1;
		Queue.push_back(std::move(Data));
		Data = CBgDrawItemData();
		if((int)Queue.size() > MaxItems)
			Queue.pop_front();
	}
	io_close(Handle);
	const int ItemsDiscarded = ItemsRead - (int)Queue.size();
	MakeSpaceFor((int)Queue.size());
	for(CBgDrawItemData &ItemData : Queue)
		AddItem(std::make_unique<CBgDrawItem>(*Graphics(), std::move(ItemData)));
	if(Verbose)
	{
		char aInfo[256];
		if(ItemsDiscarded == 0)
			str_format(aInfo, sizeof(aInfo), "Loaded %d items", ItemsRead);
		else
			str_format(aInfo, sizeof(aInfo), "Loaded %d items (discarded %d items)", ItemsRead - ItemsDiscarded, ItemsDiscarded);
		GameClient()->Echo(aInfo);
	}
	return true;
}

CBgDrawItem *CBgDraw::AddItem(std::unique_ptr<CBgDrawItem> pItem)
{
	MakeSpaceFor(1);
	if(g_Config.m_EcBgDrawMaxItems == 0)
		return nullptr;
	m_vpItems.push_back(std::move(pItem));
	m_Dirty = true;
	return m_vpItems.back().get();
}

void CBgDraw::ForgetActive(const CBgDrawItem *pItem)
{
	for(CBgDrawItem *&pActive : m_apActiveItems)
		if(pActive == pItem)
			pActive = nullptr;
}

void CBgDraw::MakeSpaceFor(int Count)
{
	const int MaxItems = g_Config.m_EcBgDrawMaxItems;
	const int Excess = (int)m_vpItems.size() + Count - MaxItems;
	if(Excess <= 0)
		return;
	const int Remove = std::min(Excess, (int)m_vpItems.size());
	for(int i = 0; i < Remove; ++i)
		ForgetActive(m_vpItems[i].get());
	m_vpItems.erase(m_vpItems.begin(), m_vpItems.begin() + Remove);
	m_Dirty = true;
}

float CBgDraw::CurrentWidth() const
{
	return (float)g_Config.m_EcBgDrawWidth * GameClient()->m_Camera.m_Zoom;
}

CBgDrawItemDataPoint CBgDraw::CurrentPoint(vec2 Pos) const
{
	return CBgDrawItemDataPoint(Pos, CurrentWidth(), color_cast<ColorRGBA>(ColorHSLA(g_Config.m_EcBgDrawColor)));
}

void CBgDraw::OnConsoleInit()
{
	Console()->Register("+bg_draw", "", CFGFLAG_CLIENT, ConBgDraw, this, "Draw on the in game background");
	Console()->Register("+bg_draw_erase", "", CFGFLAG_CLIENT, ConBgDrawErase, this, "Erase items on the in game background");
	Console()->Register("bg_draw_reset", "", CFGFLAG_CLIENT, ConBgDrawReset, this, "Reset all drawings on the background");
	Console()->Register("bg_draw_save", "?r[filename]", CFGFLAG_CLIENT, ConBgDrawSave, this, "Save drawings to a given csv file (defaults to map name)");
	Console()->Register("bg_draw_load", "?r[filename]", CFGFLAG_CLIENT, ConBgDrawLoad, this, "Load drawings from a given csv file (defaults to map name)");
}

void CBgDraw::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	const float Delta = Client()->RenderFrameTime();

	m_NextAutoSave -= Delta;
	if(m_NextAutoSave < 0.0f)
	{
		if(g_Config.m_EcBgDrawAutoSaveLoad)
			Save(nullptr, false);
		m_NextAutoSave = AUTO_SAVE_INTERVAL;
	}

	bool AnyKilled = false;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		const InputMode Input = m_aInputData[Dummy];
		CBgDrawItem *&pActive = m_apActiveItems[Dummy];
		vec2 Pos;
		if(GameClient()->m_Snap.m_SpecInfo.m_Active && Dummy == g_Config.m_ClDummy)
			Pos = GameClient()->m_Camera.m_Center;
		else
			Pos = (GameClient()->m_Controls.m_aTargetPos[Dummy] - GameClient()->m_Camera.m_Center) * GameClient()->m_Camera.m_Zoom + GameClient()->m_Camera.m_Center;

		if(Input == InputMode::DRAW)
		{
			const CBgDrawItemDataPoint Point = CurrentPoint(Pos);
			if(pActive && pActive->IsFull())
			{
				// Continue the stroke in a new item, starting where the full one ended
				const CBgDrawItemDataPoint Last = pActive->Data().back();
				pActive->Finish();
				pActive = AddItem(std::make_unique<CBgDrawItem>(*Graphics(), Last));
			}
			if(pActive)
			{
				if(pActive->AddPoint(Point))
					m_Dirty = true;
			}
			else
			{
				pActive = AddItem(std::make_unique<CBgDrawItem>(*Graphics(), Point));
			}
		}
		else if(pActive)
		{
			pActive->Finish();
			pActive = nullptr;
		}

		std::optional<vec2> &LastPos = m_aLastPos[Dummy];
		if(Input == InputMode::ERASE)
		{
			const vec2 From = LastPos.value_or(Pos);
			const float Radius = CurrentWidth() / 2.0f;
			for(const auto &pItem : m_vpItems)
			{
				if(!pItem->m_Killed && pItem->Intersects(From, Pos, Radius))
				{
					pItem->m_Killed = true;
					AnyKilled = true;
				}
			}
			LastPos = Pos;
		}
		else
		{
			LastPos = std::nullopt;
		}
	}

	// Remove extra items if the limit was lowered
	MakeSpaceFor(0);

	const float FadeTime = (float)g_Config.m_EcBgDrawFadeTime;
	const CScreenRect Screen = Graphics()->GetScreen();
	Graphics()->TextureClear();
	for(const auto &pItem : m_vpItems)
	{
		if(pItem->IsActive())
		{
			pItem->m_SecondsAge = 0.0f;
		}
		else
		{
			pItem->m_SecondsAge += Delta;
			if(FadeTime > 0.0f && pItem->m_SecondsAge > FadeTime && !pItem->m_Killed)
			{
				pItem->m_Killed = true;
				AnyKilled = true;
			}
		}
		if(!pItem->m_Killed && pItem->InView(Screen))
			pItem->Render();
	}
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);

	if(AnyKilled)
	{
		for(const auto &pItem : m_vpItems)
			if(pItem->m_Killed)
				ForgetActive(pItem.get());
		m_vpItems.erase(std::remove_if(m_vpItems.begin(), m_vpItems.end(), [](const std::unique_ptr<CBgDrawItem> &pItem) { return pItem->m_Killed; }), m_vpItems.end());
		m_Dirty = true;
	}
}

void CBgDraw::Reset()
{
	m_aInputData.fill(InputMode::NONE);
	m_aLastPos.fill(std::nullopt);
	m_apActiveItems.fill(nullptr);
	m_vpItems.clear();
}

void CBgDraw::OnMapLoad()
{
}

void CBgDraw::OnStateChange(int NewState, int OldState)
{
	if(OldState == IClient::STATE_ONLINE || OldState == IClient::STATE_DEMOPLAYBACK)
	{
		if(g_Config.m_EcBgDrawAutoSaveLoad > 0)
			Save(nullptr, false);
	}
	Reset();
	m_Dirty = false;
	m_NextAutoSave = AUTO_SAVE_INTERVAL;
	if(NewState == IClient::STATE_ONLINE || NewState == IClient::STATE_DEMOPLAYBACK)
	{
		if(g_Config.m_EcBgDrawAutoSaveLoad > 0)
			Load(nullptr, false);
		// Freshly loaded items match the file
		m_Dirty = false;
	}
}

void CBgDraw::OnShutdown()
{
	Reset();
}

CBgDraw::CBgDraw() = default;

CBgDraw::~CBgDraw() = default;
