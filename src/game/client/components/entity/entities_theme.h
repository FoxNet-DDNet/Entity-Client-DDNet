#ifndef GAME_CLIENT_COMPONENTS_ENTITY_ENTITIES_THEME_H
#define GAME_CLIENT_COMPONENTS_ENTITY_ENTITIES_THEME_H

#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <game/client/component.h>

#include <cstdint>
#include <vector>

/*
 * Decorates the entities view, the normal map view is never touched. Nothing here may get in the way
 * of the game, so there are only two places it draws in:
 *
 * - behind the tees, for everything that is in open air. The snow lying on the tiles can be moved in
 *   front of them with ec_entities_theme_winter_snow_above_tees
 * - on top of the tile layers, for what covers the tiles. Tees are drawn below the tile layers, so
 *   this has to stay within the bounds of solid tiles, which hide a tee there anyway
 */
class CEntitiesTheme : public CComponent
{
public:
	enum
	{
		THEME_NONE = 0,
		THEME_WINTER,
	};

	enum class EPass
	{
		BEHIND_TEES,
		TILE_COVER,
	};

	template<EPass PASS>
	class CRenderPass : public CComponent
	{
	public:
		CEntitiesTheme *m_pTheme = nullptr;
		int Sizeof() const override { return sizeof(*this); }
		void OnRender() override { m_pTheme->RenderPass(PASS); }
	};

	CRenderPass<EPass::BEHIND_TEES> m_RenderBehindTees;
	CRenderPass<EPass::TILE_COVER> m_RenderTileCover;

	CEntitiesTheme();
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;

	// Decides where in the entities background the falling snow belongs, returns whether any of it is not just in front
	bool PrepareSnowfallInBackground();
	void OnRenderBackgroundGroup(int GroupId);

private:
	// What is drawn gets simpler the further the camera is zoomed out
	enum
	{
		DETAIL_HIGH = 0,
		DETAIL_LOW,
		DETAIL_FAR,
		NUM_DETAILS,
	};

	class CDetail
	{
	public:
		float m_MinTilePixels; // how large a tile has to be on screen
		int m_ChunkSize; // in tiles
		int m_SnowColumns; // per tile
	};
	static const CDetail ms_aDetails[NUM_DETAILS];

	static constexpr int MAX_SNOW_COLUMNS = 8;
	// Containers are created one at a time, so this limits how much is uploaded at once
	static constexpr int MAX_CONTAINER_QUADS = 1024;
	// Chunks that are not needed are thrown away once there are more quads than this
	static constexpr int MAX_BUILT_QUADS = 800000;
	// The rest is left for what has to be built while playing on very large maps
	static constexpr int MAX_PREBUILT_QUADS = MAX_BUILT_QUADS / 4 * 3;

	// What a tile is to the snow
	enum
	{
		TILEFLAG_THEME_SOLID = 1 << 0,
		TILEFLAG_THEME_COVERABLE = 1 << 1,
		TILEFLAG_THEME_OPEN = 1 << 2,
		TILEFLAG_THEME_EDGE = 1 << 3, // coverable and next to an open tile, all others have nothing to draw
	};

	// The snow of a part of the map
	class CChunk
	{
	public:
		bool m_Built = false;
		int m_NumQuads = 0;
		int64_t m_LastUsedFrame = 0;
		// The quads in open air come first, the ones that cover tiles follow in the same containers
		int m_NumAirQuads = 0;
		std::vector<int> m_vContainers;
	};

	// The chunk that is being built. Building one takes too long for a single frame, so it is done in steps
	class CChunkBuild
	{
	public:
		CChunk *m_pChunk = nullptr;
		int m_Detail = 0;
		int m_StartX = 0;
		int m_StartY = 0;
		int m_EndX = 0;
		int m_EndY = 0;
		int m_NextStep = 0;
		size_t m_NumUploaded = 0;
	};

	class CChunkGrid
	{
	public:
		int m_Width = 0;
		int m_Height = 0;
		std::vector<CChunk> m_vChunks;
	};

	// How the snow of a tile ends on one of its sides
	enum class ESnowEdge
	{
		CONTINUE,
		LEDGE, // hangs over the edge
		WALL, // piles up against it
		END,
	};

	class CSnowQuad
	{
	public:
		IGraphics::CFreeformItem m_Item;
		ColorRGBA m_aColors[4]; // top left, top right, bottom left, bottom right
	};

	static constexpr int NUM_SNOWFALL_LAYERS = 3;
	class CSnowfallLayer
	{
	public:
		float m_Parallax;
		float m_Spacing;
		float m_FallSpeed;
		float m_MinSize;
		float m_MaxSize;
		float m_Alpha;
	};
	static const CSnowfallLayer ms_aSnowfallLayers[NUM_SNOWFALL_LAYERS];

	bool IsActive() const;
	void RenderPass(EPass Pass);

	void ClearChunk(CChunk &Chunk);
	void ClearChunks();
	void PrebuildChunks();
	void UpdateChunks();
	void StartChunkBuild(CChunk &Chunk, int Detail, int ChunkX, int ChunkY);
	void DoChunkBuildStep();
	void AddFarRow(int y, int StartX, int EndX);
	void AddFarColumn(int x, int StartY, int EndY);
	void EvictChunk();
	void RenderChunks(bool Air, bool Cover);
	int CreateContainer(const CSnowQuad *pQuads, size_t NumQuads);

	void LoadTileFlags();
	uint8_t TileFlags(int x, int y) const;
	bool IsSolid(int x, int y) const { return (TileFlags(x, y) & TILEFLAG_THEME_SOLID) != 0; }
	bool IsCoverable(int x, int y) const { return (TileFlags(x, y) & TILEFLAG_THEME_COVERABLE) != 0; }
	bool IsEdge(int x, int y) const { return (TileFlags(x, y) & TILEFLAG_THEME_EDGE) != 0; }
	bool IsOpen(int x, int y) const { return (TileFlags(x, y) & TILEFLAG_THEME_OPEN) != 0; }
	bool HasSurface(int x, int y) const { return IsEdge(x, y) && IsOpen(x, y - 1); }
	ESnowEdge SurfaceEdge(int x, int y, int Side) const;

	void AddSurface(int x, int y, int Detail);
	void AddOverhang(vec2 Edge, int Side, float Height, float Depth, int Detail);
	void AddFrost(int x, int y, int Detail);
	void AddIcicles(int x, int y);

	int SnowfallGroupByParallax(int LayerIndex) const;
	void RenderSnowfallLayer(int LayerIndex);
	void RenderSnowfallOctave(int LayerIndex, int Octave, float Alpha);

	int m_MapWidth = 0;
	int m_MapHeight = 0;
	std::vector<uint8_t> m_vTileFlags;

	CChunkGrid m_aChunkGrids[NUM_DETAILS];
	int m_Detail = -1; // the one on screen
	int m_NumBuiltQuads = 0;
	int m_BuiltSnowDepth = 0;
	int m_BuiltIceOpacity = 0;
	int64_t m_Frame = 0;
	bool m_PrebuildPending = false;
	// The chunks on screen, the same for both passes of a frame
	std::vector<const CChunk *> m_vpVisibleChunks;
	std::vector<CChunk *> m_vpBuiltChunks;

	CChunkBuild m_Build;
	// The quads of the chunk that is being built
	std::vector<CSnowQuad> m_vAirQuads;
	std::vector<CSnowQuad> m_vCoverQuads;

	double m_SnowfallTime = 0.0;
	int m_aSnowfallGroups[NUM_SNOWFALL_LAYERS] = {}; // the background group that each layer is drawn before
	bool m_aSnowfallRendered[NUM_SNOWFALL_LAYERS] = {}; // already drawn in the background this frame
	int m_FlakeContainer = -1;
	IGraphics::CTextureHandle m_FlakeTexture;
};

#endif // GAME_CLIENT_COMPONENTS_ENTITY_ENTITIES_THEME_H
