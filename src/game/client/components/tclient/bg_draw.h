#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_BG_DRAW_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_BG_DRAW_H

#include <base/vmath.h>

#include <engine/client/enums.h>
#include <engine/console.h>

#include <game/client/component.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

#define BG_DRAW_MAX_POINTS_PER_ITEM 1024

class CBgDrawItem;
class CBgDrawItemDataPoint;

class CBgDraw : public CComponent
{
private:
	float m_NextAutoSave = 0.0f;
	bool m_Dirty = false;
	// Items are heap allocated so pointers to them stay valid while the vector changes
	std::vector<std::unique_ptr<CBgDrawItem>> m_vpItems;
	std::array<CBgDrawItem *, NUM_DUMMIES> m_apActiveItems = {};
	std::array<std::optional<vec2>, NUM_DUMMIES> m_aLastPos;
	static void ConBgDraw(IConsole::IResult *pResult, void *pUserData);
	static void ConBgDrawErase(IConsole::IResult *pResult, void *pUserData);
	static void ConBgDrawReset(IConsole::IResult *pResult, void *pUserData);
	static void ConBgDrawSave(IConsole::IResult *pResult, void *pUserData);
	static void ConBgDrawLoad(IConsole::IResult *pResult, void *pUserData);
	void Reset();
	bool Save(const char *pFile, bool Verbose);
	bool Load(const char *pFile, bool Verbose);
	CBgDrawItem *AddItem(std::unique_ptr<CBgDrawItem> pItem);
	void MakeSpaceFor(int Count);
	void ForgetActive(const CBgDrawItem *pItem);
	float CurrentWidth() const;
	CBgDrawItemDataPoint CurrentPoint(vec2 Pos) const;

public:
	enum class InputMode
	{
		NONE = 0,
		DRAW = 1,
		ERASE = 2,
	};
	std::array<InputMode, NUM_DUMMIES> m_aInputData = {};

	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnRender() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnMapLoad() override;
	void OnShutdown() override;

	CBgDraw();
	~CBgDraw() override;
};

#endif
