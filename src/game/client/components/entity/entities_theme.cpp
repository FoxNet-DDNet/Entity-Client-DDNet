#include "entities_theme.h"

#include <base/math.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/map/render_layer.h>
#include <game/mapitems.h>

#include <algorithm>
#include <chrono>
#include <cmath>

static constexpr float TILE_SIZE = 32.0f;
// Width of the soft border of the snow
static constexpr float SNOW_FEATHER = 1.5f;
// Ice that fades out linearly has to start out fainter to look the same from far away
static constexpr float ICE_LINEAR_FACTOR = 0.65f;
static constexpr float FAR_FROST_LENGTH = 12.0f;

static const ColorRGBA gs_SnowColor = ColorRGBA(0.97f, 0.99f, 1.0f, 1.0f);
static const ColorRGBA gs_SnowShadeColor = ColorRGBA(0.76f, 0.86f, 0.96f, 1.0f);
static const ColorRGBA gs_IceColor = ColorRGBA(0.80f, 0.92f, 1.0f, 1.0f);

const CEntitiesTheme::CDetail CEntitiesTheme::ms_aDetails[NUM_DETAILS] = {
	{20.0f, 16, MAX_SNOW_COLUMNS},
	{7.0f, 32, 2},
	{0.0f, 128, 1},
};

// From far to near
const CEntitiesTheme::CSnowfallLayer CEntitiesTheme::ms_aSnowfallLayers[NUM_SNOWFALL_LAYERS] = {
	{0.5f, 80.0f, 35.0f, 3.0f, 5.0f, 0.35f},
	{0.75f, 110.0f, 55.0f, 4.0f, 7.0f, 0.5f},
	{1.0f, 150.0f, 80.0f, 6.0f, 10.0f, 0.7f},
};

static uint32_t Hash(int x, int y, uint32_t Seed)
{
	uint32_t Value = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ Seed * 0xcb1ab31fu;
	Value ^= Value >> 16;
	Value *= 0x7feb352du;
	Value ^= Value >> 15;
	Value *= 0x846ca68bu;
	Value ^= Value >> 16;
	return Value;
}

// 0 to 1, always the same for the same input
static float HashFloat(int x, int y, uint32_t Seed)
{
	return (Hash(x, y, Seed) & 0xffffu) / 65535.0f;
}

static float SmoothNoise(float x, int Row, uint32_t Seed)
{
	const float Cell = std::floor(x);
	const float Fraction = x - Cell;
	const float Smooth = Fraction * Fraction * (3.0f - 2.0f * Fraction);
	return mix(HashFloat((int)Cell, Row, Seed), HashFloat((int)Cell + 1, Row, Seed), Smooth);
}

// Close to a sine, but a lot faster. One wave goes from 0 to 1, works for values from 0 to 2
static float SwayWave(float x)
{
	x -= (int)x;
	return x < 0.5f ? 16.0f * x * (0.5f - x) : -16.0f * (x - 0.5f) * (1.0f - x);
}

static ColorRGBA MixColor(const ColorRGBA &From, const ColorRGBA &To, float Amount)
{
	return ColorRGBA(mix(From.r, To.r, Amount), mix(From.g, To.g, Amount), mix(From.b, To.b, Amount), mix(From.a, To.a, Amount));
}

CEntitiesTheme::CEntitiesTheme()
{
	m_RenderBehindTees.m_pTheme = this;
	m_RenderTileCover.m_pTheme = this;
}

void CEntitiesTheme::OnInit()
{
	m_FlakeContainer = Graphics()->CreateQuadContainer(false);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Graphics()->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	Graphics()->QuadContainerAddSprite(m_FlakeContainer, 1.0f);
	Graphics()->QuadContainerUpload(m_FlakeContainer);

	// A soft dot, so that flakes look the same with every particles skin
	constexpr int Size = 32;
	CImageInfo Image;
	Image.m_Width = Size;
	Image.m_Height = Size;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.Allocate();
	for(int y = 0; y < Size; y++)
	{
		for(int x = 0; x < Size; x++)
		{
			const float Distance = length(vec2(x + 0.5f, y + 0.5f) - vec2(Size / 2.0f, Size / 2.0f)) / (Size / 2.0f);
			const float Alpha = std::clamp((1.0f - Distance) * 2.0f, 0.0f, 1.0f);
			uint8_t *pPixel = &Image.m_pData[(y * Size + x) * 4];
			pPixel[0] = 255;
			pPixel[1] = 255;
			pPixel[2] = 255;
			pPixel[3] = (uint8_t)(Alpha * 255.0f);
		}
	}
	m_FlakeTexture = Graphics()->LoadTextureRawMove(Image, 0, "entities_theme_flake");
}

void CEntitiesTheme::OnMapLoad()
{
	ClearChunks();
	LoadTileFlags();
	// The tiles at the border of the map go on outside of it, so the snow does as well
	for(int Detail = 0; Detail < NUM_DETAILS; Detail++)
	{
		const int ChunkSize = ms_aDetails[Detail].m_ChunkSize;
		CChunkGrid &Grid = m_aChunkGrids[Detail];
		Grid.m_Width = m_vTileFlags.empty() ? 0 : (m_MapWidth + 2 * BorderRenderDistance + ChunkSize - 1) / ChunkSize;
		Grid.m_Height = m_vTileFlags.empty() ? 0 : (m_MapHeight + 2 * BorderRenderDistance + ChunkSize - 1) / ChunkSize;
		Grid.m_vChunks.clear();
		Grid.m_vChunks.resize((size_t)Grid.m_Width * Grid.m_Height);
	}

	m_PrebuildPending = true;
	if(g_Config.m_EcEntitiesTheme == THEME_WINTER)
		PrebuildChunks();
}

void CEntitiesTheme::OnStateChange(int NewState, int OldState)
{
	if(NewState < IClient::STATE_ONLINE)
	{
		ClearChunks();
		for(CChunkGrid &Grid : m_aChunkGrids)
			Grid = CChunkGrid();
		m_vTileFlags.clear();
	}
}

void CEntitiesTheme::LoadTileFlags()
{
	m_MapWidth = Collision()->GetWidth();
	m_MapHeight = Collision()->GetHeight();
	m_vTileFlags.clear();
	if(m_MapWidth <= 0 || m_MapHeight <= 0)
		return;

	const auto IsHookThrough = [](int Tile) {
		return Tile == TILE_THROUGH || Tile == TILE_THROUGH_CUT || Tile == TILE_THROUGH_ALL || Tile == TILE_THROUGH_DIR;
	};
	m_vTileFlags.resize((size_t)m_MapWidth * m_MapHeight);
	for(int Index = 0; Index < m_MapWidth * m_MapHeight; Index++)
	{
		const int Tile = Collision()->GetTileIndex(Index);
		const int FrontTile = Collision()->GetFrontTileIndex(Index);
		uint8_t Flags = 0;
		if(Tile == TILE_SOLID || Tile == TILE_NOHOOK)
		{
			Flags |= TILEFLAG_THEME_SOLID;
			// These look the same as any other solid tile below the snow, so keep them visible
			if(FrontTile != TILE_DEATH && !IsHookThrough(FrontTile))
				Flags |= TILEFLAG_THEME_COVERABLE;
		}
		else if(Tile != TILE_DEATH && FrontTile != TILE_DEATH)
		{
			Flags |= TILEFLAG_THEME_OPEN;
		}
		m_vTileFlags[Index] = Flags;
	}

	// Most solid tiles are surrounded by others, finding that out once makes it quick to skip them
	std::vector<uint8_t> vColumns(m_MapWidth); // the flags of the tile and the ones above and below it
	for(int y = 0; y < m_MapHeight; y++)
	{
		uint8_t *pRow = &m_vTileFlags[(size_t)y * m_MapWidth];
		const uint8_t *pAbove = y > 0 ? pRow - m_MapWidth : pRow;
		const uint8_t *pBelow = y < m_MapHeight - 1 ? pRow + m_MapWidth : pRow;
		for(int x = 0; x < m_MapWidth; x++)
			vColumns[x] = pAbove[x] | pRow[x] | pBelow[x];
		for(int x = 0; x < m_MapWidth; x++)
		{
			const uint8_t Around = vColumns[std::max(x - 1, 0)] | vColumns[x] | vColumns[std::min(x + 1, m_MapWidth - 1)];
			if((pRow[x] & TILEFLAG_THEME_COVERABLE) != 0 && (Around & TILEFLAG_THEME_OPEN) != 0)
				pRow[x] |= TILEFLAG_THEME_EDGE;
		}
	}
}

bool CEntitiesTheme::AnyEdge(int StartX, int StartY, int EndX, int EndY) const
{
	// Outside of the map the tiles at its border are repeated
	const int FirstX = std::clamp(StartX, 0, m_MapWidth - 1);
	const int LastX = std::clamp(EndX - 1, 0, m_MapWidth - 1);
	const int FirstY = std::clamp(StartY, 0, m_MapHeight - 1);
	const int LastY = std::clamp(EndY - 1, 0, m_MapHeight - 1);
	for(int y = FirstY; y <= LastY; y++)
	{
		const uint8_t *pRow = &m_vTileFlags[(size_t)y * m_MapWidth];
		uint8_t Flags = 0;
		for(int x = FirstX; x <= LastX; x++)
			Flags |= pRow[x];
		if((Flags & TILEFLAG_THEME_EDGE) != 0)
			return true;
	}
	return false;
}

uint8_t CEntitiesTheme::TileFlags(int x, int y) const
{
	return m_vTileFlags[(size_t)std::clamp(y, 0, m_MapHeight - 1) * m_MapWidth + std::clamp(x, 0, m_MapWidth - 1)];
}

bool CEntitiesTheme::IsActive() const
{
	if(g_Config.m_EcEntitiesTheme != THEME_WINTER || g_Config.m_ClOverlayEntities != 100)
		return false;
	return Client()->State() == IClient::STATE_ONLINE || Client()->State() == IClient::STATE_DEMOPLAYBACK;
}

bool CEntitiesTheme::PrepareSnowfallInBackground()
{
	if(!IsActive() || g_Config.m_EcEntitiesThemeWinterSnowfall == 0)
		return false;

	const int NumGroups = GameClient()->m_Background.NumGroups();
	bool AnyInBackground = false;
	for(int LayerIndex = 0; LayerIndex < NUM_SNOWFALL_LAYERS; LayerIndex++)
	{
		int Group = g_Config.m_EcEntitiesThemeWinterSnowfallGroup;
		if(g_Config.m_EcEntitiesThemeWinterSnowfallAutoGroup)
			Group = SnowfallGroupByParallax(LayerIndex);
		else if(Group < 0)
			Group = NumGroups;
		m_aSnowfallGroups[LayerIndex] = Group;
		AnyInBackground |= Group < NumGroups;
	}
	return AnyInBackground;
}

/*
 * What moves slower with the camera looks further away, so snow belongs in front of the last group that is
 * at least as far away as it is. Everything after that is closer and covers it. Going by the last one and
 * not by the first one that is closer keeps snow from vanishing behind a sky that comes later.
 */
int CEntitiesTheme::SnowfallGroupByParallax(int LayerIndex) const
{
	const int SnowParallax = round_to_int(ms_aSnowfallLayers[LayerIndex].m_Parallax * 100.0f);
	for(int GroupId = GameClient()->m_Background.NumGroups() - 1; GroupId >= 0; GroupId--)
	{
		const CMapItemGroup *pGroup = GameClient()->m_Background.GetGroup(GroupId);
		if(pGroup->m_NumLayers > 0 && std::max(pGroup->m_ParallaxX, pGroup->m_ParallaxY) <= SnowParallax)
			return GroupId + 1;
	}
	return 0;
}

void CEntitiesTheme::OnRenderBackgroundGroup(int GroupId)
{
	for(int LayerIndex = 0; LayerIndex < NUM_SNOWFALL_LAYERS; LayerIndex++)
	{
		// Groups without any layers are skipped, so this is not always called with the exact group
		if(m_aSnowfallRendered[LayerIndex] || GroupId < m_aSnowfallGroups[LayerIndex])
			continue;

		// The previous group has left its own parallax behind
		Graphics()->MapScreenToInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, GameClient()->m_Camera.m_Zoom);
		Graphics()->BlendNormal();
		RenderSnowfallLayer(LayerIndex);
		m_aSnowfallRendered[LayerIndex] = true;
	}
}

void CEntitiesTheme::RenderPass(EPass Pass)
{
	// Only toggling the entities keeps the snow, it is likely to be needed again soon
	if(g_Config.m_EcEntitiesTheme != THEME_WINTER && m_NumBuiltQuads > 0)
	{
		ClearChunks();
		m_PrebuildPending = true;
	}
	if(!IsActive())
		return;

	Graphics()->BlendNormal();
	if(Pass == EPass::BEHIND_TEES)
	{
		UpdateChunks();
		// What was not drawn in the background is in front of it
		for(int LayerIndex = 0; LayerIndex < NUM_SNOWFALL_LAYERS; LayerIndex++)
		{
			if(!m_aSnowfallRendered[LayerIndex])
				RenderSnowfallLayer(LayerIndex);
			m_aSnowfallRendered[LayerIndex] = false;
		}
		// All layers of a frame need the same time, so only move on after the last one. It is not allowed to jump after a long frame
		m_SnowfallTime += std::clamp(Client()->RenderFrameTime(), 0.0f, 0.1f) * GameClient()->GetAnimationPlaybackSpeed();
		RenderChunks(!g_Config.m_EcEntitiesThemeWinterSnowAboveTees, false);
	}
	else
	{
		RenderChunks(g_Config.m_EcEntitiesThemeWinterSnowAboveTees, true);
	}
}

void CEntitiesTheme::ClearChunk(CChunk &Chunk)
{
	for(int &Container : Chunk.m_vContainers)
		Graphics()->DeleteQuadContainer(Container);
	if(Chunk.m_Built)
		m_NumBuiltQuads -= Chunk.m_NumQuads;
	Chunk = CChunk();
}

void CEntitiesTheme::ClearChunks()
{
	// The chunk that is being built can already have containers
	if(m_Build.m_pChunk)
		ClearChunk(*m_Build.m_pChunk);
	m_Build = CChunkBuild();

	for(CChunk *pChunk : m_vpBuiltChunks)
		ClearChunk(*pChunk);
	m_vpBuiltChunks.clear();
	m_vpVisibleChunks.clear();
	m_Detail = -1;
}

/*
 * Builds the snow of the whole map at once, while the map is loading. Doing that while playing makes the
 * graphics backend allocate and free memory in the middle of a frame, which can take longer than the frame.
 */
void CEntitiesTheme::PrebuildChunks()
{
	m_PrebuildPending = false;
	m_BuiltSnowDepth = g_Config.m_EcEntitiesThemeWinterSnowDepth;
	m_BuiltIceOpacity = g_Config.m_EcEntitiesThemeWinterIceOpacity;
	if(m_BuiltSnowDepth == 0 || m_vTileFlags.empty())
		return;

	// The simple ones are small and cover the most, so they come first in case that not everything fits
	for(int Detail = NUM_DETAILS - 1; Detail >= 0; Detail--)
	{
		CChunkGrid &Grid = m_aChunkGrids[Detail];
		const int ChunkSize = ms_aDetails[Detail].m_ChunkSize;
		// What is outside of the map is seen the least
		for(const bool Outside : {false, true})
		{
			for(int y = 0; y < Grid.m_Height; y++)
			{
				for(int x = 0; x < Grid.m_Width; x++)
				{
					const int StartX = x * ChunkSize - BorderRenderDistance;
					const int StartY = y * ChunkSize - BorderRenderDistance;
					const bool IsOutside = StartX + ChunkSize <= 0 || StartY + ChunkSize <= 0 || StartX >= m_MapWidth || StartY >= m_MapHeight;
					CChunk &Chunk = Grid.m_vChunks[(size_t)y * Grid.m_Width + x];
					if(IsOutside != Outside || Chunk.m_Built)
						continue;
					if(m_NumBuiltQuads >= MAX_PREBUILT_QUADS)
						return;
					StartChunkBuild(Chunk, Detail, x, y);
					while(m_Build.m_pChunk)
						DoChunkBuildStep();
				}
			}
		}
	}
}

void CEntitiesTheme::UpdateChunks()
{
	using namespace std::chrono_literals;

	m_vpVisibleChunks.clear();
	m_Frame++;

	if(m_BuiltSnowDepth != g_Config.m_EcEntitiesThemeWinterSnowDepth || m_BuiltIceOpacity != g_Config.m_EcEntitiesThemeWinterIceOpacity)
	{
		ClearChunks();
		m_BuiltSnowDepth = g_Config.m_EcEntitiesThemeWinterSnowDepth;
		m_BuiltIceOpacity = g_Config.m_EcEntitiesThemeWinterIceOpacity;
	}
	if(m_BuiltSnowDepth == 0 || m_vTileFlags.empty())
		return;
	// Only when the theme was just turned on, otherwise this has been done while loading the map
	if(m_PrebuildPending)
		PrebuildChunks();

	const CScreenRect ScreenRect = Graphics()->GetScreen();
	const float TilePixels = TILE_SIZE * Graphics()->ScreenWidth() / ScreenRect.Width();
	int WantedDetail = 0;
	while(WantedDetail < NUM_DETAILS - 1 && TilePixels < ms_aDetails[WantedDetail].m_MinTilePixels)
		WantedDetail++;

	const auto ForEachChunk = [&](int Detail, int NumChunksAround, auto &&Function) {
		// One tile of margin, since snow reaches into the tiles next to its own
		CChunkGrid &Grid = m_aChunkGrids[Detail];
		const float ChunkWorldSize = ms_aDetails[Detail].m_ChunkSize * TILE_SIZE;
		const float Margin = (BorderRenderDistance + 1) * TILE_SIZE;
		const int StartX = std::max((int)std::floor((ScreenRect.m_TopLeft.x + Margin - 2 * TILE_SIZE) / ChunkWorldSize) - NumChunksAround, 0);
		const int StartY = std::max((int)std::floor((ScreenRect.m_TopLeft.y + Margin - 2 * TILE_SIZE) / ChunkWorldSize) - NumChunksAround, 0);
		const int EndX = std::min((int)std::floor((ScreenRect.m_BottomRight.x + Margin) / ChunkWorldSize) + NumChunksAround, Grid.m_Width - 1);
		const int EndY = std::min((int)std::floor((ScreenRect.m_BottomRight.y + Margin) / ChunkWorldSize) + NumChunksAround, Grid.m_Height - 1);
		for(int y = StartY; y <= EndY; y++)
		{
			for(int x = StartX; x <= EndX; x++)
				Function(Grid.m_vChunks[(size_t)y * Grid.m_Width + x], x, y);
		}
	};

	// Finds the next chunk to build and returns whether there is none
	const auto StartNextBuild = [&](int NumChunksAround) {
		bool Complete = true;
		ForEachChunk(WantedDetail, NumChunksAround, [&](CChunk &Chunk, int x, int y) {
			Chunk.m_LastUsedFrame = m_Frame;
			if(Chunk.m_Built || !Complete)
				return;
			Complete = false;
			if(!m_Build.m_pChunk)
				StartChunkBuild(Chunk, WantedDetail, x, y);
		});
		return Complete;
	};

	// Only a small part of the frame is spent on building, or it would be noticeable as a drop in the FPS.
	// The chunks around the screen are built ahead of time, so usually there is no need to hurry
	const std::chrono::nanoseconds FrameTime = std::chrono::nanoseconds((int64_t)(Client()->RenderFrameTime() * 1e9));
	const std::chrono::nanoseconds BuildStart = time_get_nanoseconds();
	bool ScreenComplete = StartNextBuild(0);
	const std::chrono::nanoseconds MaxBuildTime = ScreenComplete ? std::clamp<std::chrono::nanoseconds>(FrameTime / 40, 20us, 250us) : std::clamp<std::chrono::nanoseconds>(FrameTime / 10, 50us, 1500us);
	if(ScreenComplete)
		StartNextBuild(1);
	while(m_Build.m_pChunk && time_get_nanoseconds() - BuildStart < MaxBuildTime)
	{
		DoChunkBuildStep();
		if(!m_Build.m_pChunk && !ScreenComplete)
			ScreenComplete = StartNextBuild(0);
	}

	// Stay with the previous detail until the new one is ready, so that the snow never disappears
	if(ScreenComplete || m_Detail == -1)
		m_Detail = WantedDetail;
	ForEachChunk(m_Detail, 0, [&](CChunk &Chunk, int x, int y) {
		if(!Chunk.m_Built)
			return;
		Chunk.m_LastUsedFrame = m_Frame;
		m_vpVisibleChunks.push_back(&Chunk);
	});

	if(m_NumBuiltQuads > MAX_BUILT_QUADS)
		EvictChunk();
}

// Throws away the chunk that was not needed for the longest time. Just one per frame, that is faster than they are built
void CEntitiesTheme::EvictChunk()
{
	const auto Oldest = std::min_element(m_vpBuiltChunks.begin(), m_vpBuiltChunks.end(), [](const CChunk *pLeft, const CChunk *pRight) {
		return pLeft->m_LastUsedFrame < pRight->m_LastUsedFrame;
	});
	if(Oldest == m_vpBuiltChunks.end() || (*Oldest)->m_LastUsedFrame == m_Frame)
		return;
	ClearChunk(**Oldest);
	*Oldest = m_vpBuiltChunks.back();
	m_vpBuiltChunks.pop_back();
}

void CEntitiesTheme::StartChunkBuild(CChunk &Chunk, int Detail, int ChunkX, int ChunkY)
{
	m_vAirQuads.clear();
	m_vCoverQuads.clear();

	const int ChunkSize = ms_aDetails[Detail].m_ChunkSize;
	m_Build = CChunkBuild();
	m_Build.m_pChunk = &Chunk;
	m_Build.m_Detail = Detail;
	m_Build.m_StartX = ChunkX * ChunkSize - BorderRenderDistance;
	m_Build.m_StartY = ChunkY * ChunkSize - BorderRenderDistance;
	m_Build.m_EndX = std::min(m_Build.m_StartX + ChunkSize, m_MapWidth + BorderRenderDistance);
	m_Build.m_EndY = std::min(m_Build.m_StartY + ChunkSize, m_MapHeight + BorderRenderDistance);
	// Large parts of most maps have no snow at all, there is no need to go through their tiles one by one
	if(!AnyEdge(m_Build.m_StartX, m_Build.m_StartY, m_Build.m_EndX, m_Build.m_EndY))
	{
		m_Build.m_EndX = m_Build.m_StartX;
		m_Build.m_EndY = m_Build.m_StartY;
	}
}

// Adds a row or column of tiles, or uploads a part of the quads once all of them are there
void CEntitiesTheme::DoChunkBuildStep()
{
	CChunk &Chunk = *m_Build.m_pChunk;
	const int NumRows = m_Build.m_EndY - m_Build.m_StartY;
	const int NumColumns = m_Build.m_Detail == DETAIL_FAR ? m_Build.m_EndX - m_Build.m_StartX : 0;
	if(m_Build.m_NextStep < NumRows)
	{
		const int y = m_Build.m_StartY + m_Build.m_NextStep;
		m_Build.m_NextStep++;
		if(m_Build.m_Detail == DETAIL_FAR)
		{
			AddFarRow(y, m_Build.m_StartX, m_Build.m_EndX);
			return;
		}
		for(int x = m_Build.m_StartX; x < m_Build.m_EndX; x++)
		{
			if(!IsEdge(x, y))
				continue;
			AddFrost(x, y, m_Build.m_Detail);
			AddIcicles(x, y);
			if(HasSurface(x, y))
				AddSurface(x, y, m_Build.m_Detail);
		}
		return;
	}
	if(m_Build.m_NextStep < NumRows + NumColumns)
	{
		AddFarColumn(m_Build.m_StartX + m_Build.m_NextStep - NumRows, m_Build.m_StartY, m_Build.m_EndY);
		m_Build.m_NextStep++;
		return;
	}

	if(m_Build.m_NumUploaded == 0)
	{
		Chunk.m_NumAirQuads = m_vAirQuads.size();
		Chunk.m_NumQuads = m_vAirQuads.size() + m_vCoverQuads.size();
		m_vAirQuads.insert(m_vAirQuads.end(), m_vCoverQuads.begin(), m_vCoverQuads.end());
	}
	const size_t NumQuads = std::min<size_t>(Chunk.m_NumQuads - m_Build.m_NumUploaded, MAX_CONTAINER_QUADS);
	if(NumQuads > 0)
	{
		Chunk.m_vContainers.push_back(CreateContainer(&m_vAirQuads[m_Build.m_NumUploaded], NumQuads));
		m_Build.m_NumUploaded += NumQuads;
	}
	if(m_Build.m_NumUploaded == (size_t)Chunk.m_NumQuads)
	{
		Chunk.m_Built = true;
		m_NumBuiltQuads += Chunk.m_NumQuads;
		m_vpBuiltChunks.push_back(&Chunk);
		m_Build = CChunkBuild();
	}
}

// Calls the function with the bounds of every group of tiles in a row that match
template<typename FMatches, typename FFunction>
static void ForEachRun(int Start, int End, FMatches &&Matches, FFunction &&Function)
{
	int RunStart = Start;
	for(int i = Start; i <= End; i++)
	{
		if(i < End && Matches(i))
			continue;
		if(i > RunStart)
			Function(RunStart * TILE_SIZE, i * TILE_SIZE);
		RunStart = i + 1;
	}
}

// From far away only the rough shape is visible, so whole rows and columns of tiles share their quads
void CEntitiesTheme::AddFarRow(int y, int StartX, int EndX)
{
	// Slightly thicker, or it would get lost between the pixels
	const float Height = m_BuiltSnowDepth * 0.8f;
	const float Depth = std::min(m_BuiltSnowDepth * 1.4f, TILE_SIZE);
	const ColorRGBA Frost = gs_IceColor.WithAlpha(m_BuiltIceOpacity / 100.0f * ICE_LINEAR_FACTOR);
	const ColorRGBA Transparent = gs_IceColor.WithAlpha(0.0f);

	const float Top = y * TILE_SIZE;
	const float Bottom = Top + TILE_SIZE;
	ForEachRun(StartX, EndX, [&](int x) { return HasSurface(x, y); }, [&](float Left, float Right) {
		m_vAirQuads.push_back({IGraphics::CFreeformItem(Left, Top - Height, Right, Top - Height, Left, Top, Right, Top),
			{gs_SnowColor, gs_SnowColor, gs_SnowColor, gs_SnowColor}});
		m_vCoverQuads.push_back({IGraphics::CFreeformItem(Left, Top, Right, Top, Left, Top + Depth, Right, Top + Depth),
			{gs_SnowColor, gs_SnowColor, gs_SnowShadeColor, gs_SnowShadeColor}}); });
	ForEachRun(StartX, EndX, [&](int x) { return IsEdge(x, y) && IsOpen(x, y + 1); }, [&](float Left, float Right) { m_vCoverQuads.push_back({IGraphics::CFreeformItem(Left, Bottom - FAR_FROST_LENGTH, Right, Bottom - FAR_FROST_LENGTH, Left, Bottom, Right, Bottom),
																 {Transparent, Transparent, Frost, Frost}}); });
}

void CEntitiesTheme::AddFarColumn(int x, int StartY, int EndY)
{
	const ColorRGBA Frost = gs_IceColor.WithAlpha(m_BuiltIceOpacity / 100.0f * ICE_LINEAR_FACTOR);
	const ColorRGBA Transparent = gs_IceColor.WithAlpha(0.0f);
	for(const int Side : {-1, 1})
	{
		const float Outer = (Side < 0 ? x : x + 1) * TILE_SIZE;
		const float Inner = Outer - Side * FAR_FROST_LENGTH;
		ForEachRun(StartY, EndY, [&](int y) { return IsEdge(x, y) && IsOpen(x + Side, y); }, [&](float Top, float Bottom) { m_vCoverQuads.push_back({IGraphics::CFreeformItem(Outer, Top, Inner, Top, Outer, Bottom, Inner, Bottom),
																	    {Frost, Transparent, Frost, Transparent}}); });
	}
}

int CEntitiesTheme::CreateContainer(const CSnowQuad *pQuads, size_t NumQuads)
{
	const int Container = Graphics()->CreateQuadContainer(false);
	Graphics()->QuadContainerAddQuads(Container, pQuads, NumQuads);
	Graphics()->QuadContainerUpload(Container);
	return Container;
}

void CEntitiesTheme::RenderChunks(bool Air, bool Cover)
{
	if(m_vpVisibleChunks.empty() || (!Air && !Cover))
		return;

	Graphics()->TextureClear();
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	for(const CChunk *pChunk : m_vpVisibleChunks)
	{
		const int Start = Air ? 0 : pChunk->m_NumAirQuads;
		const int End = Cover ? pChunk->m_NumQuads : pChunk->m_NumAirQuads;
		int ContainerStart = 0;
		for(const int Container : pChunk->m_vContainers)
		{
			const int DrawStart = std::max(Start - ContainerStart, 0);
			const int DrawEnd = std::min(End - ContainerStart, std::min(pChunk->m_NumQuads - ContainerStart, MAX_CONTAINER_QUADS));
			if(DrawStart < DrawEnd)
				Graphics()->RenderQuadContainer(Container, DrawStart, DrawEnd - DrawStart);
			ContainerStart += MAX_CONTAINER_QUADS;
		}
	}
}

CEntitiesTheme::ESnowEdge CEntitiesTheme::SurfaceEdge(int x, int y, int Side) const
{
	if(HasSurface(x + Side, y))
		return ESnowEdge::CONTINUE;
	if(IsSolid(x + Side, y - 1))
		return ESnowEdge::WALL;
	if(IsOpen(x + Side, y))
		return ESnowEdge::LEDGE;
	return ESnowEdge::END;
}

void CEntitiesTheme::AddSurface(int x, int y, int Detail)
{
	constexpr float RoundLength = 12.0f;
	constexpr float DriftLength = 24.0f;

	const int NumColumns = ms_aDetails[Detail].m_SnowColumns;
	const float ColumnWidth = TILE_SIZE / NumColumns;
	const float SnowDepth = m_BuiltSnowDepth;
	const vec2 TilePos = vec2(x, y) * TILE_SIZE;
	const ESnowEdge aEdges[2] = {SurfaceEdge(x, y, -1), SurfaceEdge(x, y, 1)};

	// How far the snow reaches above and into the tile, at the borders of the columns. The noise goes
	// by the position in the map, so that the snow of neighboring tiles lines up
	float aHeights[MAX_SNOW_COLUMNS + 1];
	float aDepths[MAX_SNOW_COLUMNS + 1];
	for(int i = 0; i <= NumColumns; i++)
	{
		const float Offset = i * ColumnWidth;
		const float WorldX = TilePos.x + Offset;

		aHeights[i] = SnowDepth * (0.35f + 0.5f * SmoothNoise(WorldX / 44.0f, y, 1));
		aDepths[i] = SnowDepth * (0.5f + 0.7f * SmoothNoise(WorldX / 36.0f, y, 2) + 0.8f * SmoothNoise(WorldX / 11.0f, y, 3));

		for(int Side = 0; Side < 2; Side++)
		{
			const float Distance = Side == 0 ? Offset : TILE_SIZE - Offset;
			const float Inverse = std::max(1.0f - Distance / RoundLength, 0.0f);
			const float Round = std::sqrt(1.0f - Inverse * Inverse);
			if(aEdges[Side] == ESnowEdge::LEDGE)
			{
				aHeights[i] *= 1.0f - 0.35f * Inverse * Inverse;
				aDepths[i] *= 1.0f - 0.35f * Inverse * Inverse;
			}
			else if(aEdges[Side] == ESnowEdge::WALL)
			{
				const float DriftInverse = std::max(1.0f - Distance / DriftLength, 0.0f);
				aHeights[i] += SnowDepth * 0.6f * DriftInverse * DriftInverse;
				aDepths[i] *= Round;
			}
			else if(aEdges[Side] == ESnowEdge::END)
			{
				aHeights[i] *= Round;
				aDepths[i] *= Round;
			}
		}
		aDepths[i] = std::clamp(aDepths[i], 0.0f, TILE_SIZE - SNOW_FEATHER);
	}

	const ColorRGBA SnowTransparent = gs_SnowColor.WithAlpha(0.0f);
	const ColorRGBA ShadeTransparent = gs_SnowShadeColor.WithAlpha(0.0f);
	for(int i = 0; i < NumColumns; i++)
	{
		const float Left = TilePos.x + i * ColumnWidth;
		const float Right = Left + ColumnWidth;
		const float TopLeft = TilePos.y - aHeights[i];
		const float TopRight = TilePos.y - aHeights[i + 1];
		const float BottomLeft = TilePos.y + aDepths[i];
		const float BottomRight = TilePos.y + aDepths[i + 1];

		m_vAirQuads.push_back({IGraphics::CFreeformItem(Left, TopLeft, Right, TopRight, Left, TilePos.y, Right, TilePos.y),
			{gs_SnowColor, gs_SnowColor, gs_SnowColor, gs_SnowColor}});
		m_vCoverQuads.push_back({IGraphics::CFreeformItem(Left, TilePos.y, Right, TilePos.y, Left, BottomLeft, Right, BottomRight),
			{gs_SnowColor, gs_SnowColor, gs_SnowShadeColor, gs_SnowShadeColor}});

		if(Detail == DETAIL_HIGH)
		{
			m_vAirQuads.push_back({IGraphics::CFreeformItem(Left, TopLeft - SNOW_FEATHER, Right, TopRight - SNOW_FEATHER, Left, TopLeft, Right, TopRight),
				{SnowTransparent, SnowTransparent, gs_SnowColor, gs_SnowColor}});
			m_vCoverQuads.push_back({IGraphics::CFreeformItem(Left, BottomLeft, Right, BottomRight, Left, BottomLeft + SNOW_FEATHER, Right, BottomRight + SNOW_FEATHER),
				{gs_SnowShadeColor, gs_SnowShadeColor, ShadeTransparent, ShadeTransparent}});
		}
	}

	if(aEdges[0] == ESnowEdge::LEDGE)
		AddOverhang(TilePos, -1, aHeights[0], aDepths[0], Detail);
	if(aEdges[1] == ESnowEdge::LEDGE)
		AddOverhang(TilePos + vec2(TILE_SIZE, 0.0f), 1, aHeights[NumColumns], aDepths[NumColumns], Detail);
}

// Rounds the snow off where it reaches past the edge of a tile. This is in open air
void CEntitiesTheme::AddOverhang(vec2 Edge, int Side, float Height, float Depth, int Detail)
{
	const int NumSteps = Detail == DETAIL_HIGH ? 5 : 2;
	const float Length = std::min(m_BuiltSnowDepth * 0.5f, 5.0f);

	for(int i = 0; i < NumSteps; i++)
	{
		const vec2 Direction0 = direction(pi / 2.0f * i / NumSteps);
		const vec2 Direction1 = direction(pi / 2.0f * (i + 1) / NumSteps);
		// Starts straight up and down at the edge and ends pointing away from it
		const float Out0 = Side * Direction0.y;
		const float Out1 = Side * Direction1.y;
		const float Up0 = Direction0.x;
		const float Up1 = Direction1.x;

		const vec2 Center0 = Edge + vec2(Out0 * Length, 0.0f);
		const vec2 Center1 = Edge + vec2(Out1 * Length, 0.0f);
		const vec2 Top0 = Center0 - vec2(0.0f, Height * Up0);
		const vec2 Top1 = Center1 - vec2(0.0f, Height * Up1);
		const vec2 Bottom0 = Center0 + vec2(0.0f, Depth * Up0);
		const vec2 Bottom1 = Center1 + vec2(0.0f, Depth * Up1);
		const ColorRGBA BottomColor0 = MixColor(gs_SnowColor, gs_SnowShadeColor, Up0);
		const ColorRGBA BottomColor1 = MixColor(gs_SnowColor, gs_SnowShadeColor, Up1);

		m_vAirQuads.push_back({IGraphics::CFreeformItem(Top0, Top1, Center0, Center1),
			{gs_SnowColor, gs_SnowColor, gs_SnowColor, gs_SnowColor}});
		m_vAirQuads.push_back({IGraphics::CFreeformItem(Center0, Center1, Bottom0, Bottom1),
			{gs_SnowColor, gs_SnowColor, BottomColor0, BottomColor1}});

		if(Detail == DETAIL_HIGH)
		{
			const vec2 FeatherUp0 = vec2(Out0, -Up0) * SNOW_FEATHER;
			const vec2 FeatherUp1 = vec2(Out1, -Up1) * SNOW_FEATHER;
			const vec2 FeatherDown0 = vec2(Out0, Up0) * SNOW_FEATHER;
			const vec2 FeatherDown1 = vec2(Out1, Up1) * SNOW_FEATHER;
			const ColorRGBA Transparent = gs_SnowColor.WithAlpha(0.0f);
			m_vAirQuads.push_back({IGraphics::CFreeformItem(Top0 + FeatherUp0, Top1 + FeatherUp1, Top0, Top1),
				{Transparent, Transparent, gs_SnowColor, gs_SnowColor}});
			m_vAirQuads.push_back({IGraphics::CFreeformItem(Bottom0, Bottom1, Bottom0 + FeatherDown0, Bottom1 + FeatherDown1),
				{BottomColor0, BottomColor1, BottomColor0.WithAlpha(0.0f), BottomColor1.WithAlpha(0.0f)}});
		}
	}
}

/*
 * A thin layer of ice that fades out with the distance to the closest open tile. Going by the distance
 * instead of by the sides of the tile is what makes it follow corners, both inner and outer ones.
 * It stays see-through, since hook and unhook still have to be told apart.
 */
void CEntitiesTheme::AddFrost(int x, int y, int Detail)
{
	constexpr float FrostLength = 14.0f;

	bool aaOpen[3][3]; // y, x
	bool AnyOpen = false;
	for(int OffsetY = 0; OffsetY < 3; OffsetY++)
	{
		for(int OffsetX = 0; OffsetX < 3; OffsetX++)
		{
			aaOpen[OffsetY][OffsetX] = IsOpen(x + OffsetX - 1, y + OffsetY - 1);
			AnyOpen |= aaOpen[OffsetY][OffsetX];
		}
	}
	if(!AnyOpen)
		return;

	// A corner is never closer than the open side next to it. Without this, flat ground would be cut up for nothing
	for(const int OffsetY : {0, 2})
	{
		for(const int OffsetX : {0, 2})
			aaOpen[OffsetY][OffsetX] = aaOpen[OffsetY][OffsetX] && !aaOpen[OffsetY][1] && !aaOpen[1][OffsetX];
	}

	// Only cut the tile into smaller pieces close to what is open
	float aLinesX[10];
	float aLinesY[10];
	const auto MakeLines = [&](float *pLines, bool Start, bool End) {
		int NumLines = 0;
		pLines[NumLines++] = 0.0f;
		if(Start)
		{
			if(Detail == DETAIL_HIGH)
			{
				pLines[NumLines++] = 3.0f;
				pLines[NumLines++] = 6.5f;
				pLines[NumLines++] = 10.0f;
			}
			pLines[NumLines++] = FrostLength;
		}
		if(End)
		{
			pLines[NumLines++] = TILE_SIZE - FrostLength;
			if(Detail == DETAIL_HIGH)
			{
				pLines[NumLines++] = TILE_SIZE - 10.0f;
				pLines[NumLines++] = TILE_SIZE - 6.5f;
				pLines[NumLines++] = TILE_SIZE - 3.0f;
			}
		}
		pLines[NumLines++] = TILE_SIZE;
		return NumLines;
	};
	const int NumLinesX = MakeLines(aLinesX, aaOpen[0][0] || aaOpen[1][0] || aaOpen[2][0], aaOpen[0][2] || aaOpen[1][2] || aaOpen[2][2]);
	const int NumLinesY = MakeLines(aLinesY, aaOpen[0][0] || aaOpen[0][1] || aaOpen[0][2], aaOpen[2][0] || aaOpen[2][1] || aaOpen[2][2]);

	float aaAlphas[10][10]; // y, x
	for(int LineY = 0; LineY < NumLinesY; LineY++)
	{
		for(int LineX = 0; LineX < NumLinesX; LineX++)
		{
			const float aDistancesX[3] = {aLinesX[LineX], 0.0f, TILE_SIZE - aLinesX[LineX]};
			const float aDistancesY[3] = {aLinesY[LineY], 0.0f, TILE_SIZE - aLinesY[LineY]};
			float Distance = FrostLength;
			for(int OffsetY = 0; OffsetY < 3; OffsetY++)
			{
				for(int OffsetX = 0; OffsetX < 3; OffsetX++)
				{
					if(aaOpen[OffsetY][OffsetX])
						Distance = std::min(Distance, length(vec2(aDistancesX[OffsetX], aDistancesY[OffsetY])));
				}
			}
			const float Amount = 1.0f - Distance / FrostLength;
			aaAlphas[LineY][LineX] = m_BuiltIceOpacity / 100.0f * (Detail == DETAIL_HIGH ? Amount * Amount : ICE_LINEAR_FACTOR * Amount);
		}
	}

	const vec2 TilePos = vec2(x, y) * TILE_SIZE;
	for(int LineY = 0; LineY < NumLinesY - 1; LineY++)
	{
		for(int LineX = 0; LineX < NumLinesX - 1; LineX++)
		{
			const float TopLeft = aaAlphas[LineY][LineX];
			const float TopRight = aaAlphas[LineY][LineX + 1];
			const float BottomLeft = aaAlphas[LineY + 1][LineX];
			const float BottomRight = aaAlphas[LineY + 1][LineX + 1];
			if(TopLeft <= 0.0f && TopRight <= 0.0f && BottomLeft <= 0.0f && BottomRight <= 0.0f)
				continue;

			const float Left = TilePos.x + aLinesX[LineX];
			const float Right = TilePos.x + aLinesX[LineX + 1];
			const float Top = TilePos.y + aLinesY[LineY];
			const float Bottom = TilePos.y + aLinesY[LineY + 1];
			// A quad is split from its top left to its bottom right, which has to go along the corner to look round
			if(std::abs(TopLeft - BottomRight) <= std::abs(TopRight - BottomLeft))
			{
				m_vCoverQuads.push_back({IGraphics::CFreeformItem(Left, Top, Right, Top, Left, Bottom, Right, Bottom),
					{gs_IceColor.WithAlpha(TopLeft), gs_IceColor.WithAlpha(TopRight), gs_IceColor.WithAlpha(BottomLeft), gs_IceColor.WithAlpha(BottomRight)}});
			}
			else
			{
				m_vCoverQuads.push_back({IGraphics::CFreeformItem(Right, Top, Left, Top, Right, Bottom, Left, Bottom),
					{gs_IceColor.WithAlpha(TopRight), gs_IceColor.WithAlpha(TopLeft), gs_IceColor.WithAlpha(BottomRight), gs_IceColor.WithAlpha(BottomLeft)}});
			}
		}
	}
}

void CEntitiesTheme::AddIcicles(int x, int y)
{
	if(!IsOpen(x, y + 1) || HashFloat(x, y, 4) > 0.3f)
		return;

	const float Top = (y + 1) * TILE_SIZE;
	const int NumIcicles = 1 + (int)(Hash(x, y, 5) % 3);
	const ColorRGBA Base = gs_IceColor.WithAlpha(0.9f);
	const ColorRGBA Tip = gs_SnowColor.WithAlpha(0.35f);
	for(int i = 0; i < NumIcicles; i++)
	{
		const float Center = x * TILE_SIZE + (i + 0.25f + 0.5f * HashFloat(x, y, 10 + i)) * TILE_SIZE / NumIcicles;
		const float HalfWidth = 1.5f + HashFloat(x, y, 20 + i);
		const float Length = m_BuiltSnowDepth * (0.6f + 1.0f * HashFloat(x, y, 30 + i));
		m_vAirQuads.push_back({IGraphics::CFreeformItem(Center - HalfWidth, Top, Center + HalfWidth, Top, Center, Top + Length, Center, Top + Length),
			{Base, Base, Tip, Tip}});
	}
}

/*
 * Flakes are not simulated. Every layer is an endless grid with one flake per cell that moves down
 * as a whole, so where they are only depends on the time and just the cells on screen are looked at.
 * The tile layers are drawn on top of them, which makes them disappear when they reach a solid tile.
 */
void CEntitiesTheme::RenderSnowfallLayer(int LayerIndex)
{
	if(g_Config.m_EcEntitiesThemeWinterSnowfall == 0)
		return;

	// About how many flakes of a layer can be on screen before switching to larger ones
	constexpr float TargetFlakes = 900.0f;
	// How much of the way to the next octave is spent fading over to it
	constexpr float FadeLength = 0.6f;

	// Zoomed out there would be more and more flakes that get smaller and smaller, so every octave has
	// a quarter of the flakes at twice the size. They fade into each other to not be noticed
	const CSnowfallLayer &Layer = ms_aSnowfallLayers[LayerIndex];
	const CScreenRect ScreenRect = Graphics()->GetScreen();
	const float Density = g_Config.m_EcEntitiesThemeWinterSnowfall / 50.0f;
	const float NumFlakes = ScreenRect.Width() * ScreenRect.Height() * Density / (Layer.m_Spacing * Layer.m_Spacing);
	const float OctavePosition = std::max(std::log2(NumFlakes / TargetFlakes) / 2.0f, 0.0f);
	const int Octave = (int)OctavePosition;
	const float Fade = std::min((OctavePosition - Octave) / FadeLength, 1.0f);

	Graphics()->TextureSet(m_FlakeTexture);
	if(Fade < 1.0f)
		RenderSnowfallOctave(LayerIndex, Octave, 1.0f - Fade);
	if(Fade > 0.0f)
		RenderSnowfallOctave(LayerIndex, Octave + 1, Fade);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Graphics()->TextureClear();
}

void CEntitiesTheme::RenderSnowfallOctave(int LayerIndex, int Octave, float Alpha)
{
	constexpr int MaxFlakes = (int)GRAPHICS_MAX_PARTICLES_RENDER_COUNT;
	constexpr float WindSpeed = 10.0f;
	IGraphics::SRenderSpriteInfo aFlakes[MaxFlakes];

	const CSnowfallLayer &Layer = ms_aSnowfallLayers[LayerIndex];
	const CScreenRect ScreenRect = Graphics()->GetScreen();
	const vec2 LayerOffset = GameClient()->m_Camera.m_Center * (1.0f - Layer.m_Parallax);
	const float Scale = std::exp2((float)Octave);
	const float Spacing = Layer.m_Spacing / std::sqrt(g_Config.m_EcEntitiesThemeWinterSnowfall / 50.0f) * Scale;
	const uint32_t Seed = 50 + (LayerIndex + Octave * NUM_SNOWFALL_LAYERS) * 10;

	const float Sway = Spacing * 0.3f;
	const float Margin = Layer.m_MaxSize * Scale;
	const float Left = ScreenRect.m_TopLeft.x - LayerOffset.x - Margin;
	const float Right = ScreenRect.m_BottomRight.x - LayerOffset.x + Margin;
	const float Top = ScreenRect.m_TopLeft.y - LayerOffset.y - Margin;
	const float Bottom = ScreenRect.m_BottomRight.y - LayerOffset.y + Margin;

	const double Wind = m_SnowfallTime * WindSpeed * Layer.m_Parallax;
	const int StartX = (int)std::floor((Left - Sway - Wind) / Spacing) - 1;
	const int EndX = (int)std::floor((Right + Sway - Wind) / Spacing);

	int NumFlakes = 0;
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Layer.m_Alpha * Alpha);
	const auto Flush = [&]() {
		if(NumFlakes > 0)
			Graphics()->RenderQuadContainerAsSpriteMultiple(m_FlakeContainer, 0, NumFlakes, aFlakes);
		NumFlakes = 0;
	};

	for(int x = StartX; x <= EndX; x++)
	{
		// Columns fall at different speeds, or the grid would be visible
		const double Fall = m_SnowfallTime * Layer.m_FallSpeed * (0.75f + 0.5f * HashFloat(x, 0, Seed));
		const int StartY = (int)std::floor((Top - Fall) / Spacing) - 1;
		const int EndY = (int)std::floor((Bottom - Fall) / Spacing);
		// The part of the sway that is the same for the whole column, from 0 to 1
		const double ColumnSway = m_SnowfallTime * (0.4f + 0.5f * HashFloat(x, 1, Seed)) / (2.0 * pi);
		const float SwayOffset = (float)(ColumnSway - std::floor(ColumnSway));
		// Only these get large enough to need the precision, everything per flake is relative to them
		const float ColumnX = (float)((double)x * Spacing + Wind);
		const float ColumnY = (float)((double)StartY * Spacing + Fall);
		for(int y = StartY; y <= EndY; y++)
		{
			// There are a lot of flakes, so get everything that is random about one out of just two hashes
			constexpr float HashScale = 1.0f / 65535.0f;
			const uint32_t PosHash = Hash(x, y, Seed + 1);
			const float PosY = ColumnY + ((y - StartY) + (PosHash >> 16) * HashScale) * Spacing;
			if(PosY < Top || PosY > Bottom)
				continue;
			const uint32_t LookHash = Hash(x, y, Seed + 2);
			const float PosX = ColumnX + (PosHash & 0xffffu) * HashScale * Spacing + SwayWave(SwayOffset + (LookHash & 0xffffu) * HashScale) * Sway;
			if(PosX < Left || PosX > Right)
				continue;

			if(NumFlakes == MaxFlakes)
				Flush();
			IGraphics::SRenderSpriteInfo &Flake = aFlakes[NumFlakes++];
			Flake.m_Pos = vec2(PosX, PosY) + LayerOffset;
			Flake.m_Scale = mix(Layer.m_MinSize, Layer.m_MaxSize, (LookHash >> 16) * HashScale) * Scale;
			Flake.m_Rotation = 0.0f;
		}
	}
	Flush();
}
