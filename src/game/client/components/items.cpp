/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "items.h"

#include <base/log.h>
#include <base/math.h>

#include <engine/demo.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/components/effects.h>
#include <game/client/gameclient.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/door.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/gun.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/light.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/projectile_data.h>
#include <game/mapitems.h>

void CItems::RenderProjectile(const CProjectileData *pCurrent, int ItemId, const CScreenRect &ScreenRect, bool LocalWorld)
{
	int CurWeapon = std::clamp(pCurrent->m_Type, 0, NUM_WEAPONS - 1);

	// get positions
	float Curvature = 0;
	float Speed = 0;
	const CTuningParams *pTuning = GameClient()->GetTuning(pCurrent->m_TuneZone);
	if(CurWeapon == WEAPON_GRENADE)
	{
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
	}
	else if(CurWeapon == WEAPON_SHOTGUN)
	{
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
	}
	else if(CurWeapon == WEAPON_GUN)
	{
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
	}

	bool LocalPlayerInGame = false;

	if(GameClient()->m_Snap.m_pLocalInfo)
		LocalPlayerInGame = GameClient()->m_aClients[GameClient()->m_Snap.m_pLocalInfo->m_ClientId].m_Team != TEAM_SPECTATORS;

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	if(!GameClient()->IsWorldPaused() && !GameClient()->IsDemoPlaybackPaused())
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);

	bool IsOtherTeam = (pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0 && GameClient()->IsOtherTeam(pCurrent->m_Owner));

	int PredictionTick = Client()->GetPredictionTick();

	float Ct;
	// EClient: a projectile from a locally simulated world was stamped on the prediction clock, so
	// it has to be aged against that one. Measured against the server clock below, which trails by
	// the prediction margin, it starts life at a negative age and stays invisible for about a ping.
	if(LocalWorld || (GameClient()->Predict() && GameClient()->AntiPingGrenade() && LocalPlayerInGame && !IsOtherTeam))
		Ct = ((float)(PredictionTick - 1 - pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
	else
		Ct = (Client()->PrevGameTick(g_Config.m_ClDummy) - pCurrent->m_StartTick) / (float)Client()->GameTickSpeed() + s_LastGameTickTime;
	if(Ct < 0)
	{
		if(Ct > -s_LastGameTickTime / 2)
		{
			// Fixup the timing which might be screwed during demo playback because
			// s_LastGameTickTime depends on the system timer, while the other part
			// (Client()->PrevGameTick(g_Config.m_ClDummy) - pCurrent->m_StartTick) / (float)Client()->GameTickSpeed()
			// is virtually constant (for projectiles fired on the current game tick):
			// (x - (x+2)) / 50 = -0.04
			//
			// We have a strict comparison for the passed time being more than the time between ticks
			// if(CurtickStart > m_Info.m_CurrentTime) in CDemoPlayer::Update()
			// so on the practice the typical value of s_LastGameTickTime varies from 0.02386 to 0.03999
			// which leads to Ct from -0.00001 to -0.01614.
			// Round up those to 0.0 to fix missing rendering of the projectile.
			Ct = 0;
		}
		else
		{
			return; // projectile haven't been shot yet
		}
	}

	vec2 Pos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, Ct);
	if(!ScreenRect.Inside(Pos))
		return;
	vec2 PrevPos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, Ct - 0.001f);

	// EClient: as solid as the tee that fired it, bystanders in local practice included
	float Alpha = (pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0) ? GameClient()->TeeRenderAlpha(pCurrent->m_Owner) : 1.f;

	vec2 Vel = Pos - PrevPos;

	// add particle for this projectile
	// don't check for validity of the projectile for the current weapon here, so particle effects are rendered for mod compatibility
	if(CurWeapon == WEAPON_GRENADE)
	{
		GameClient()->m_Effects.SmokeTrail(Pos, Vel * -1, Alpha, 0.0f);
		static float s_Time = 0.0f;
		static float s_LastLocalTime = LocalTime();
		s_Time += (LocalTime() - s_LastLocalTime) * GameClient()->GetAnimationPlaybackSpeed();
		Graphics()->QuadsSetRotation(s_Time * pi * 2 * 2 + ItemId);
		s_LastLocalTime = LocalTime();
	}
	else
	{
		GameClient()->m_Effects.BulletTrail(Pos, Alpha, 0.0f);

		if(length(Vel) > 0.00001f)
			Graphics()->QuadsSetRotation(angle(Vel));
		else
			Graphics()->QuadsSetRotation(0);
	}

	if(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon].IsValid())
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon]);
		Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aProjectileOffset[CurWeapon], Pos.x, Pos.y);
	}
}

void CItems::RenderPickup(const CNetObj_Pickup *pPrev, const CNetObj_Pickup *pCurrent, bool IsPredicted, int Flags)
{
	int CurWeapon = std::clamp(pCurrent->m_Subtype, 0, NUM_WEAPONS - 1);
	int QuadOffset = 2;
	float IntraTick = IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);
	vec2 Pos = mix(vec2(pPrev->m_X, pPrev->m_Y), vec2(pCurrent->m_X, pCurrent->m_Y), IntraTick);
	if(pCurrent->m_Type == POWERUP_HEALTH)
	{
		QuadOffset = m_PickupHealthOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupHealth);
	}
	else if(pCurrent->m_Type == POWERUP_FREEZE)
	{
		QuadOffset = m_PickupFreezeOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupFreeze);
	}
	else if(pCurrent->m_Type == POWERUP_ARMOR)
	{
		QuadOffset = m_PickupArmorOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupArmor);
	}
	else if(pCurrent->m_Type == POWERUP_WEAPON)
	{
		QuadOffset = m_aPickupWeaponOffset[CurWeapon];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeapons[CurWeapon]);
	}
	else if(pCurrent->m_Type == POWERUP_NINJA)
	{
		QuadOffset = m_PickupNinjaOffset;
		if(Flags & PICKUPFLAG_ROTATE)
			GameClient()->m_Effects.PowerupShine(Pos, vec2(18, 96), 1.0f);
		else
			GameClient()->m_Effects.PowerupShine(Pos, vec2(96, 18), 1.0f);

		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupNinja);
	}
	else if(pCurrent->m_Type >= POWERUP_ARMOR_SHOTGUN && pCurrent->m_Type <= POWERUP_ARMOR_LASER)
	{
		QuadOffset = m_aPickupWeaponArmorOffset[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeaponArmor[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN]);
	}
	else
	{
		return;
	}
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	vec2 Scale = vec2(1, 1);
	if(Flags & PICKUPFLAG_XFLIP)
		Scale.x = -Scale.x;

	if(Flags & PICKUPFLAG_YFLIP)
		Scale.y = -Scale.y;

	if(Flags & PICKUPFLAG_ROTATE)
	{
		Graphics()->QuadsSetRotation(90.f * (pi / 180));
		std::swap(Scale.x, Scale.y);

		if(pCurrent->m_Type == POWERUP_NINJA)
		{
			if(Flags & PICKUPFLAG_XFLIP)
				Pos.y += 10.0f;
			else
				Pos.y -= 10.0f;
		}
	}
	else
	{
		if(pCurrent->m_Type == POWERUP_NINJA)
		{
			if(Flags & PICKUPFLAG_XFLIP)
				Pos.x += 10.0f;
			else
				Pos.x -= 10.0f;
		}
	}

	static float s_Time = 0.0f;
	static float s_LastLocalTime = LocalTime();
	float Offset = Pos.y / 32.0f + Pos.x / 32.0f;
	s_Time += (LocalTime() - s_LastLocalTime) * GameClient()->GetAnimationPlaybackSpeed();
	Pos += direction(s_Time * 2.0f + Offset) * 2.5f;
	s_LastLocalTime = LocalTime();

	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y, Scale.x, Scale.y);
	Graphics()->QuadsSetRotation(0);
}

void CItems::RenderFlags()
{
	for(int Flag = 0; Flag < GameClient()->m_Snap.m_NumFlags; ++Flag)
	{
		RenderFlag(GameClient()->m_Snap.m_apPrevFlags[Flag], GameClient()->m_Snap.m_apFlags[Flag],
			GameClient()->m_Snap.m_pPrevGameDataObj, GameClient()->m_Snap.m_pGameDataObj);
	}
}

void CItems::RenderFlag(const CNetObj_Flag *pPrev, const CNetObj_Flag *pCurrent, const CNetObj_GameData *pPrevGameData, const CNetObj_GameData *pCurGameData)
{
	vec2 Pos = mix(vec2(pPrev->m_X, pPrev->m_Y), vec2(pCurrent->m_X, pCurrent->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
	if(pCurGameData)
	{
		int FlagCarrier = (pCurrent->m_Team == TEAM_RED) ? pCurGameData->m_FlagCarrierRed : pCurGameData->m_FlagCarrierBlue;
		// use the flagcarriers position if available
		if(FlagCarrier >= 0 && GameClient()->m_Snap.m_aCharacters[FlagCarrier].m_Active)
			Pos = GameClient()->m_aClients[FlagCarrier].m_RenderPos;

		// make sure that the flag isn't interpolated between capture and return
		if(pPrevGameData &&
			((pCurrent->m_Team == TEAM_RED && pPrevGameData->m_FlagCarrierRed != pCurGameData->m_FlagCarrierRed) ||
				(pCurrent->m_Team == TEAM_BLUE && pPrevGameData->m_FlagCarrierBlue != pCurGameData->m_FlagCarrierBlue)))
			Pos = vec2(pCurrent->m_X, pCurrent->m_Y);
	}

	float Size = 42.0f;
	int QuadOffset;
	if(pCurrent->m_Team == TEAM_RED)
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagRed);
		QuadOffset = m_RedFlagOffset;
	}
	else
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagBlue);
		QuadOffset = m_BlueFlagOffset;
	}
	Graphics()->QuadsSetRotation(0.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y - Size * 0.75f);
}

void CItems::RenderLaser(const CLaserData *pCurrent, bool IsPredicted)
{
	int Type = std::clamp(pCurrent->m_Type, -1, NUM_LASERTYPES - 1);
	int ColorIn, ColorOut;
	switch(Type)
	{
	case LASERTYPE_RIFLE:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
		break;
	case LASERTYPE_SHOTGUN:
		ColorOut = g_Config.m_ClLaserShotgunOutlineColor;
		ColorIn = g_Config.m_ClLaserShotgunInnerColor;
		break;
	case LASERTYPE_DOOR:
		ColorOut = g_Config.m_ClLaserDoorOutlineColor;
		ColorIn = g_Config.m_ClLaserDoorInnerColor;
		break;
	case LASERTYPE_FREEZE:
		ColorOut = g_Config.m_ClLaserFreezeOutlineColor;
		ColorIn = g_Config.m_ClLaserFreezeInnerColor;
		break;
	case LASERTYPE_DRAGGER:
		ColorOut = g_Config.m_ClLaserDraggerOutlineColor;
		ColorIn = g_Config.m_ClLaserDraggerInnerColor;
		break;
	case LASERTYPE_GUN:
	case LASERTYPE_PLASMA:
		if(pCurrent->m_Subtype == LASERGUNTYPE_FREEZE || pCurrent->m_Subtype == LASERGUNTYPE_EXPFREEZE)
		{
			ColorOut = g_Config.m_ClLaserFreezeOutlineColor;
			ColorIn = g_Config.m_ClLaserFreezeInnerColor;
		}
		else
		{
			ColorOut = g_Config.m_ClLaserRifleOutlineColor;
			ColorIn = g_Config.m_ClLaserRifleInnerColor;
		}
		break;
	default:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
	}

	// EClient: without extra info there is no owner to judge, so it stays solid as it always did
	float Alpha = (pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0) ? GameClient()->TeeRenderAlpha(pCurrent->m_Owner) : 1.0f;

	const ColorRGBA OuterColor = color_cast<ColorRGBA>(ColorHSLA(ColorOut).WithAlpha(Alpha));
	const ColorRGBA InnerColor = color_cast<ColorRGBA>(ColorHSLA(ColorIn).WithAlpha(Alpha));

	float Ticks;
	float TicksHead = Client()->GameTick(g_Config.m_ClDummy);
	if(Type == LASERTYPE_DOOR && !g_Config.m_ClRevertDoorDesign) // EClient
	{
		Ticks = 1.0f;
	}
	else if(IsPredicted)
	{
		int PredictionTick = Client()->GetPredictionTick();
		Ticks = (float)(PredictionTick - pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy);
		TicksHead += Client()->PredIntraGameTick(g_Config.m_ClDummy);
	}
	else
	{
		Ticks = (float)(Client()->GameTick(g_Config.m_ClDummy) - pCurrent->m_StartTick) + Client()->IntraGameTick(g_Config.m_ClDummy);
		TicksHead += Client()->IntraGameTick(g_Config.m_ClDummy);
	}

	if(Type == LASERTYPE_DRAGGER)
	{
		TicksHead *= (((pCurrent->m_Subtype >> 1) % 3) * 4.0f) + 1;
		TicksHead *= (pCurrent->m_Subtype & 1) ? -1 : 1;
	}
	RenderLaser(pCurrent->m_From, pCurrent->m_To, OuterColor, InnerColor, Ticks, TicksHead, Type);
}

void CItems::RenderLaser(vec2 From, vec2 Pos, ColorRGBA OuterColor, ColorRGBA InnerColor, float TicksBody, float TicksHead, int Type) const
{
	float Len = distance(Pos, From);

	if(Len > 0)
	{
		if(Type == LASERTYPE_DRAGGER)
		{
			// rubber band effect
			float Thickness = std::sqrt(Len) / 5.f;
			TicksBody = std::clamp(Thickness, 1.0f, 5.0f);
		}
		vec2 Dir = normalize_pre_length(Pos - From, Len);

		float Ms = TicksBody * 1000.0f / Client()->GameTickSpeed();
		float a;
		if(Type == LASERTYPE_RIFLE || Type == LASERTYPE_SHOTGUN)
		{
			int TuneZone = (Client()->State() == IClient::STATE_ONLINE && GameClient()->m_GameWorld.m_WorldConfig.m_UseTuneZones) ? Collision()->IsTune(Collision()->GetMapIndex(From)) : 0;
			a = Ms / GameClient()->GetTuning(TuneZone)->m_LaserBounceDelay;
		}
		else
		{
			a = Ms / CTuningParams::DEFAULT.m_LaserBounceDelay;
		}
		a = std::clamp(a, 0.0f, 1.0f);
		float Ia = 1 - a;

		Graphics()->TextureClear();
		Graphics()->QuadsBegin();

		// do outline
		Graphics()->SetColor(OuterColor);
		vec2 Out = vec2(Dir.y, -Dir.x) * (7.0f * Ia);

		IGraphics::CFreeformItem Freeform(
			From - Out, From + Out,
			Pos - Out, Pos + Out);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		// do inner
		Out = vec2(Dir.y, -Dir.x) * (5.0f * Ia);
		vec2 ExtraOutlinePos = Dir;
		vec2 ExtraOutlineFrom = Type == LASERTYPE_DOOR ? vec2(0, 0) : Dir;
		Graphics()->SetColor(InnerColor); // center

		Freeform = IGraphics::CFreeformItem(
			From - Out + ExtraOutlineFrom, From + Out + ExtraOutlineFrom,
			Pos - Out - ExtraOutlinePos, Pos + Out - ExtraOutlinePos);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		Graphics()->QuadsEnd();
	}

	// render head
	if(Type == LASERTYPE_DOOR && !g_Config.m_ClRevertDoorDesign) // EClient
	{
		Graphics()->TextureClear();
		Graphics()->QuadsSetRotation(0);
		Graphics()->SetColor(OuterColor);
		Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 8.0f, Pos.y - 8.0f);
		Graphics()->SetColor(InnerColor);
		Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 6.0f, Pos.y - 6.0f, 6.f / 8.f, 6.f / 8.f);
	}
	else if(Type == LASERTYPE_DRAGGER)
	{
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpritePulley);
		for(int Inner = 0; Inner < 2; ++Inner)
		{
			Graphics()->SetColor(Inner ? InnerColor : OuterColor);

			float Size = Inner ? 4.f / 5.f : 1.f;

			// circle at laser end
			if(Len > 0)
			{
				Graphics()->QuadsSetRotation(0);
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, From.x, From.y, Size, Size);
			}

			//rotating orbs
			Size = Inner ? 0.75f - 1.f / 5.f : 0.75f;
			for(int Orb = 0; Orb < 3; ++Orb)
			{
				vec2 Offset(10.f, 0);
				Offset = rotate(Offset, Orb * 120 + TicksHead);
				Graphics()->QuadsSetRotation(TicksHead + Orb * pi * 2.f / 3.f); // rotate the sprite as well, as it might be customized
				Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, From.x + Offset.x, From.y + Offset.y, Size, Size);
			}
		}
	}
	else if(Type == LASERTYPE_FREEZE)
	{
		float Pulsation = 6.f / 5.f + 1.f / 10.f * std::sin(TicksHead / 2.f);
		float Angle = angle(Pos - From);
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteHectagon);
		Graphics()->QuadsSetRotation(Angle);
		Graphics()->SetColor(OuterColor);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, 6.f / 5.f * Pulsation, 6.f / 5.f * Pulsation);
		Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteParticleSnowflake);
		// snowflakes are white
		Graphics()->SetColor(ColorRGBA(1.f, 1.f, 1.f));
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, Pulsation, Pulsation);
	}
	else
	{
		int CurParticle = (int)TicksHead % 3;
		Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle]);
		Graphics()->QuadsSetRotation((int)TicksHead);
		Graphics()->SetColor(OuterColor);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y);
		Graphics()->SetColor(InnerColor);
		Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y, 20.f / 24.f, 20.f / 24.f);
	}
}

void CItems::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	bool IsSuper = GameClient()->IsLocalCharSuper();
	int Ticks = Client()->GameTick(g_Config.m_ClDummy) % Client()->GameTickSpeed();
	bool BlinkingPickup = (Ticks % 22) < 4;
	bool BlinkingGun = (Ticks % 22) < 4;
	bool BlinkingDragger = (Ticks % 22) < 4;
	bool BlinkingProj = (Ticks % 20) < 2;
	bool BlinkingProjEx = (Ticks % 6) < 2;
	bool BlinkingLight = (Ticks % 6) < 2;
	int SwitcherTeam = GameClient()->SwitchStateTeam();
	int DraggerStartTick = std::max((Client()->GameTick(g_Config.m_ClDummy) / 7) * 7, Client()->GameTick(g_Config.m_ClDummy) - 4);
	int GunStartTick = (Client()->GameTick(g_Config.m_ClDummy) / 7) * 7;

	bool UsePredicted = GameClient()->Predict() && GameClient()->AntiPingGunfire();
	// EClient: while practice runs, the world entities on screen are the practice world's, not the
	// server's. It keeps switch state of its own, and the set it keeps is built out of the map
	// rather than out of whatever is in view of the real tee, which is standing still somewhere
	// else entirely -- so the server's would at best be drawn on top of the practice ones and at
	// worst draw them open while practice has them shut.
	const bool PracticeOwnsWorldEntities = GameClient()->m_LocalPractice.IsActive();
	auto &aSwitchers = GameClient()->Switchers();

	CScreenRect ScreenRectLaser = Graphics()->GetScreen();
	CScreenRect ScreenRectProjectile = ScreenRectLaser;
	CScreenRect ScreenRectPickup = ScreenRectLaser;

	constexpr float TileSize = 64.0f;
	ScreenRectProjectile.Expand(TileSize);
	ScreenRectLaser.Expand(TileSize / 2.0f);
	ScreenRectPickup.Expand(1.75f * TileSize, 0.75f * TileSize);

	auto IsLaserInside = [&](const CLaserData &LaserData) -> bool {
		const vec2 &From = LaserData.m_From;
		const vec2 &To = LaserData.m_To;
		return !((From.x < ScreenRectLaser.m_TopLeft.x && To.x < ScreenRectLaser.m_TopLeft.x) || (From.x > ScreenRectLaser.m_BottomRight.x && To.x > ScreenRectLaser.m_BottomRight.x) ||
			 (From.y < ScreenRectLaser.m_TopLeft.y && To.y < ScreenRectLaser.m_TopLeft.y) || (From.y > ScreenRectLaser.m_BottomRight.y && To.y > ScreenRectLaser.m_BottomRight.y));
	};

	// EClient: pulled out of the one call it used to be so that the practice world, which has no
	// snapshot behind it and would otherwise draw nothing it fires, can go through the same path
	auto RenderPredictedEntities = [&](CGameWorld *pWorld, const std::vector<SSwitchers> &vSwitchers, bool LocalWorld) {
		{
			CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_PROJECTILE);
			while(CProjectile *pProj = static_cast<CProjectile *>(Iterator.Next()))
			{
				if(!IsSuper && pProj->m_Number > 0 && pProj->m_Number < (int)vSwitchers.size() && !vSwitchers[pProj->m_Number].m_aStatus[SwitcherTeam] && (pProj->m_Explosive ? BlinkingProjEx : BlinkingProj))
					continue;

				CProjectileData Data = pProj->GetData();
				RenderProjectile(&Data, pProj->GetId(), ScreenRectProjectile, LocalWorld);
			}
		}
		{
			CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_LASER);
			while(CEntity *pEnt = Iterator.Next())
			{
				auto *const pLaser = dynamic_cast<CLaser *>(pEnt);
				if(!pLaser || pLaser->GetOwner() < 0 || !GameClient()->m_aClients[pLaser->GetOwner()].m_IsPredictedLocal)
					continue;
				CLaserData Data = pLaser->GetData();
				if(!IsLaserInside(Data))
					continue;
				RenderLaser(&Data, true);
			}
		}
		{
			CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_PICKUP);
			while(CPickup *pPickup = static_cast<CPickup *>(Iterator.Next()))
			{
				if(!IsSuper && pPickup->m_Layer == LAYER_SWITCH && pPickup->m_Number > 0 && pPickup->m_Number < (int)vSwitchers.size() && !vSwitchers[pPickup->m_Number].m_aStatus[SwitcherTeam] && BlinkingPickup)
					continue;

				// EClient: in the practice world these are the only pickups there are to draw. Most of
				// them sit on a plain tile and so would never pass the test the real world uses to
				// decide which of the two halves draws which, and the snapshot pass below leaves the
				// server's alone for as long as practice runs.
				if(!LocalWorld && !pPickup->InDDNetTile())
					continue;
				// A practice world covers far more map than a screen does, so unlike the handful the
				// real world draws here these are worth culling
				if(LocalWorld && !ScreenRectPickup.Inside(pPickup->m_Pos))
					continue;

				if(auto *pPrev = (CPickup *)pWorld->GetEntity(pPickup->GetId(), CGameWorld::ENTTYPE_PICKUP))
				{
					CNetObj_Pickup Data, Prev;
					pPickup->FillInfo(&Data);
					pPrev->FillInfo(&Prev);
					RenderPickup(&Prev, &Data, true, pPickup->Flags());
				}
			}
		}
		// EClient: and the draggers, which the real world leaves to the snapshot entirely. Written
		// out the way the server snaps them: a beam from the dragger to whichever tee it has hold
		// of, or nothing but the dragger itself where it rests.
		if(LocalWorld)
		{
			// Doors come out of the world that owns them rather than out of pWorld, which is a copy
			// and deliberately has none; see CLocalPractice::DoorWorld. They never move, so there
			// is nothing a previous world would have interpolated anyway.
			{
				CGameWorld::CEntityIterator Iterator(GameClient()->m_LocalPractice.DoorWorld(), CGameWorld::ENTTYPE_DOOR);
				while(CEntity *pEnt = Iterator.Next())
				{
					auto *const pDoor = dynamic_cast<CDoor *>(pEnt);
					if(!pDoor)
						continue;
					const bool Inactive = !IsSuper && pDoor->m_Number > 0 && pDoor->m_Number < (int)vSwitchers.size() && !vSwitchers[pDoor->m_Number].m_aStatus[SwitcherTeam];

					CLaserData Data = {};
					// A door whose switch is off, or that a super tee is looking at, is drawn as
					// nothing: both ends collapse onto the door itself
					Data.m_From = (Inactive || IsSuper) ? pDoor->m_Pos : pDoor->To();
					Data.m_To = pDoor->m_Pos;
					Data.m_StartTick = Client()->GameTick(g_Config.m_ClDummy);
					Data.m_ExtraInfo = true;
					Data.m_Owner = -1;
					Data.m_Type = LASERTYPE_DOOR;
					Data.m_SwitchNumber = pDoor->m_Number;
					if(!IsLaserInside(Data))
						continue;
					RenderLaser(&Data);
				}
			}
			{
				CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_DRAGGER);
				while(CEntity *pEnt = Iterator.Next())
				{
					auto *const pDragger = dynamic_cast<CDragger *>(pEnt);
					if(!pDragger)
						continue;
					if(!IsSuper && pDragger->m_Layer == LAYER_SWITCH && pDragger->m_Number > 0 && pDragger->m_Number < (int)vSwitchers.size() && !vSwitchers[pDragger->m_Number].m_aStatus[SwitcherTeam] && BlinkingDragger)
						continue;

					const CCharacter *pTarget = pWorld->GetCharacterById(pDragger->GetTargetId());

					CLaserData Data = {};
					Data.m_From = pDragger->m_Pos;
					Data.m_To = pTarget ? pTarget->m_Pos : pDragger->m_Pos;
					Data.m_StartTick = DraggerStartTick;
					Data.m_ExtraInfo = true;
					Data.m_Owner = -1;
					Data.m_Type = LASERTYPE_DRAGGER;
					Data.m_SwitchNumber = pDragger->m_Number;
					Data.m_Subtype = (pDragger->GetIgnoreWalls() ? 1 : 0) | ((round_to_int(pDragger->GetStrength()) - 1) << 1);
					if(!IsLaserInside(Data))
						continue;
					RenderLaser(&Data);
				}
			}
			{
				CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_GUN);
				while(CEntity *pEnt = Iterator.Next())
				{
					auto *const pGun = static_cast<CGun *>(pEnt);
					const bool Inactive = !IsSuper && pGun->m_Number > 0 && pGun->m_Number < (int)vSwitchers.size() && !vSwitchers[pGun->m_Number].m_aStatus[SwitcherTeam];
					if(Inactive && BlinkingGun)
						continue;

					CLaserData Data = {};
					Data.m_From = pGun->m_Pos;
					Data.m_To = pGun->m_Pos;
					Data.m_StartTick = GunStartTick;
					Data.m_ExtraInfo = true;
					Data.m_Owner = -1;
					Data.m_Type = LASERTYPE_GUN;
					Data.m_SwitchNumber = pGun->m_Number;
					Data.m_Subtype = (pGun->GetExplosive() ? 1 : 0) | (pGun->GetFreeze() ? 2 : 0);
					if(!IsLaserInside(Data))
						continue;
					RenderLaser(&Data);
				}
			}
			{
				CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_LIGHT);
				while(CEntity *pEnt = Iterator.Next())
				{
					auto *const pLight = static_cast<CLight *>(pEnt);
					const bool Inactive = !IsSuper && pLight->m_Number > 0 && pLight->m_Number < (int)vSwitchers.size() && !vSwitchers[pLight->m_Number].m_aStatus[SwitcherTeam];
					if(Inactive && BlinkingLight)
						continue;

					CLaserData Data = {};
					// CLight::Snap sends the beam from where it ends back to the light, and collapses it
					// onto the light itself while its switch is off or the tee is super
					Data.m_From = (Inactive || IsSuper) ? pLight->m_Pos : pLight->To();
					Data.m_To = pLight->m_Pos;
					Data.m_StartTick = DraggerStartTick;
					Data.m_ExtraInfo = true;
					Data.m_Owner = -1;
					Data.m_Type = LASERTYPE_FREEZE;
					Data.m_SwitchNumber = pLight->m_Number;
					if(!IsLaserInside(Data))
						continue;
					RenderLaser(&Data);
				}
			}
			{
				CGameWorld::CEntityIterator Iterator(pWorld, CGameWorld::ENTTYPE_PLASMA);
				while(CEntity *pEnt = Iterator.Next())
				{
					auto *const pPlasma = static_cast<CPlasma *>(pEnt);

					CLaserData Data = {};
					Data.m_From = pPlasma->m_Pos;
					Data.m_To = pPlasma->m_Pos;
					Data.m_StartTick = pPlasma->GetEvalTick();
					Data.m_ExtraInfo = true;
					Data.m_Owner = pPlasma->GetForClientId();
					Data.m_Type = LASERTYPE_PLASMA;
					Data.m_SwitchNumber = pPlasma->m_Number;
					Data.m_Subtype = (pPlasma->GetExplosive() ? 1 : 0) | (pPlasma->GetFreeze() ? 2 : 0);
					if(!IsLaserInside(Data))
						continue;
					// The only one of these whose start tick is this world's own, so the only one that
					// has to be measured against the prediction clock rather than the server's
					RenderLaser(&Data, true);
				}
			}
		}
	};

	if(UsePredicted)
		RenderPredictedEntities(&GameClient()->m_PrevPredictedWorld, aSwitchers, false);

	// EClient: the practice world keeps switchers of its own, so it is asked for its own rather
	// than checked against the server's. Drawn as the practice tee's, or its projectiles come out
	// at the opacity of the real tee they were fired past.
	if(GameClient()->m_LocalPractice.IsActive())
	{
		CLocalPractice::CScope PracticeScope(&GameClient()->m_LocalPractice);
		RenderPredictedEntities(GameClient()->m_LocalPractice.PrevRenderWorld(), GameClient()->m_LocalPractice.PrevRenderWorld()->Switchers(), true);
	}

	for(const CSnapEntities &Ent : GameClient()->SnapEntities())
	{
		const IClient::CSnapItem Item = Ent.m_Item;
		const void *pData = Item.m_pData;
		const CNetObj_EntityEx *pEntEx = Ent.m_pDataEx;

		if(Item.m_Type == NETOBJTYPE_PROJECTILE || Item.m_Type == NETOBJTYPE_DDRACEPROJECTILE || Item.m_Type == NETOBJTYPE_DDNETPROJECTILE)
		{
			CProjectileData Data = ExtractProjectileInfo(Item.m_Type, pData, &GameClient()->m_GameWorld, pEntEx);
			bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aSwitchers.size() && !aSwitchers[Data.m_SwitchNumber].m_aStatus[SwitcherTeam];
			if(Inactive && (Data.m_Explosive ? BlinkingProjEx : BlinkingProj))
				continue;
			if(UsePredicted)

			{
				if(auto *pProj = (CProjectile *)GameClient()->m_GameWorld.FindMatch(Item.m_Id, Item.m_Type, pData))
				{
					bool IsOtherTeam = GameClient()->IsOtherTeam(pProj->GetOwner());
					if(pProj->m_LastRenderTick <= 0 && (pProj->m_Type != WEAPON_SHOTGUN || (!pProj->m_Freeze && !pProj->m_Explosive)) // skip ddrace shotgun bullets
						&& (pProj->m_Type == WEAPON_SHOTGUN || absolute(length(pProj->m_Direction) - 1.f) < 0.02f) // workaround to skip grenades on ball mod
						&& (pProj->GetOwner() < 0 || !GameClient()->m_aClients[pProj->GetOwner()].m_IsPredictedLocal || IsOtherTeam) // skip locally predicted projectiles
						&& !Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id))
					{
						ReconstructSmokeTrail(&Data, pProj->m_DestroyTick);
					}
					pProj->m_LastRenderTick = Client()->GameTick(g_Config.m_ClDummy);
					if(!IsOtherTeam)
						continue;
				}
			}
			RenderProjectile(&Data, Item.m_Id, ScreenRectProjectile);
		}
		else if(Item.m_Type == NETOBJTYPE_PICKUP || Item.m_Type == NETOBJTYPE_DDNETPICKUP)
		{
			CPickupData Data = ExtractPickupInfo(Item.m_Type, pData, pEntEx);
			// EClient: while practice runs its world owns the map's pickups and draws its own, so
			// the server's would only be drawn on top of them. The ones marked unpredictable are
			// not the map's -- that is the weapon a tee is carrying, drawn over its head -- so
			// those still come from here.
			if(PracticeOwnsWorldEntities && !(Data.m_Flags & PICKUPFLAG_NO_PREDICT))
				continue;
			if(!ScreenRectPickup.Inside(Data.m_Pos))
				continue;
			bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aSwitchers.size() && !aSwitchers[Data.m_SwitchNumber].m_aStatus[SwitcherTeam];

			if(Inactive && BlinkingPickup)
				continue;
			if(UsePredicted)
			{
				auto *pPickup = (CPickup *)GameClient()->m_GameWorld.FindMatch(Item.m_Id, Item.m_Type, pData);
				if(pPickup && pPickup->InDDNetTile())
					continue;
			}
			const void *pPrev = Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id);
			if(pPrev)
				RenderPickup((const CNetObj_Pickup *)pPrev, (const CNetObj_Pickup *)pData, false, Data.m_Flags);
		}
		else if(Item.m_Type == NETOBJTYPE_LASER || Item.m_Type == NETOBJTYPE_DDNETLASER)
		{
			if(UsePredicted)
			{
				auto *pLaser = dynamic_cast<CLaser *>(GameClient()->m_GameWorld.FindMatch(Item.m_Id, Item.m_Type, pData));
				if(pLaser && pLaser->GetOwner() >= 0 && GameClient()->m_aClients[pLaser->GetOwner()].m_IsPredictedLocal)
					continue;
			}

			CLaserData Data = ExtractLaserInfo(Item.m_Type, pData, &GameClient()->m_GameWorld, pEntEx);
			// EClient: every laser object the map is behind -- doors, draggers, turrets, freeze
			// lasers and their plasma -- is the practice world's to draw while practice runs, since
			// it has its own switch state and its own set, reaching further than the part of the
			// map the server is sending. What is left is the tees' own shots, and anything from a
			// server too old to say which it sent.
			if(PracticeOwnsWorldEntities && Data.m_Type >= 0 &&
				Data.m_Type != LASERTYPE_RIFLE && Data.m_Type != LASERTYPE_SHOTGUN)
				continue;
			if(!IsLaserInside(Data))
				continue;
			bool Inactive = !IsSuper && Data.m_SwitchNumber > 0 && Data.m_SwitchNumber < (int)aSwitchers.size() && !aSwitchers[Data.m_SwitchNumber].m_aStatus[SwitcherTeam];

			bool IsEntBlink = false;
			int EntStartTick = -1;
			if(Data.m_Type == LASERTYPE_FREEZE)
			{
				IsEntBlink = BlinkingLight;
				EntStartTick = DraggerStartTick;
			}
			else if(Data.m_Type == LASERTYPE_GUN)
			{
				IsEntBlink = BlinkingGun;
				EntStartTick = GunStartTick;
			}
			else if(Data.m_Type == LASERTYPE_DRAGGER)
			{
				IsEntBlink = BlinkingDragger;
				EntStartTick = DraggerStartTick;
			}
			else if(Data.m_Type == LASERTYPE_DOOR)
			{
				if(Data.m_Predict && (Inactive || IsSuper))
				{
					Data.m_From.x = Data.m_To.x;
					Data.m_From.y = Data.m_To.y;
				}
				EntStartTick = Client()->GameTick(g_Config.m_ClDummy);
			}
			else
			{
				IsEntBlink = BlinkingDragger;
				EntStartTick = Client()->GameTick(g_Config.m_ClDummy);
			}

			if(Data.m_Predict && Inactive && IsEntBlink)
			{
				continue;
			}

			if(Data.m_StartTick <= 0 && EntStartTick != -1)
			{
				Data.m_StartTick = EntStartTick;
			}

			RenderLaser(&Data);
		}
		else if(Item.m_Type == NETOBJTYPE_COSMETICPICKUP)
		{
			const void *pPrev = Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id);
			if(pPrev)
				RenderCosmeticPickup((const CNetObj_CosmeticPickup *)pPrev, (const CNetObj_CosmeticPickup *)pData);
		}
		else if(Item.m_Type == NETOBJTYPE_COSMETICLASER)
		{
			const void *pPrev = Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id);
			if(pPrev)
				RenderCosmeticLaser((const CNetObj_CosmeticLaser *)pPrev, (const CNetObj_CosmeticLaser *)pData);
		}
		else if(Item.m_Type == NETOBJTYPE_COSMETICPROJECTILE)
		{
			const void *pPrev = Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id);
			if(pPrev)
				RenderCosmeticProjectile((const CNetObj_CosmeticProjectile *)pPrev, (const CNetObj_CosmeticProjectile *)pData);
		}
	}

	RenderFlags();

	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
}

void CItems::OnInit()
{
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	m_ItemsQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_RedFlagOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, -21.f, -42.f, 42.f, 84.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_BlueFlagOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, -21.f, -42.f, 42.f, 84.f);

	float ScaleX, ScaleY;
	Graphics()->GetSpriteScale(SPRITE_PICKUP_HEALTH, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupHealthOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupArmorOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	Graphics()->GetSpriteScale(SPRITE_PICKUP_FREEZE, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupFreezeOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteBody, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		m_aPickupWeaponOffset[i] = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
	}
	Graphics()->GetSpriteScale(SPRITE_PICKUP_NINJA, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PickupNinjaOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 128.f * ScaleX, 128.f * ScaleY);

	for(int i = 0; i < 4; i++)
	{
		Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_SHOTGUN + i, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		m_aPickupWeaponArmorOffset[i] = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	}

	for(int &ProjectileOffset : m_aProjectileOffset)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		ProjectileOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 32.f);
	}

	for(int &ParticleSplatOffset : m_aParticleSplatOffset)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		ParticleSplatOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 24.f);
	}

	Graphics()->GetSpriteScale(SPRITE_PART_PULLEY, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_PulleyHeadOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 20.f * ScaleX);

	Graphics()->GetSpriteScale(SPRITE_PART_HECTAGON, ScaleX, ScaleY);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	m_FreezeHeadOffset = Graphics()->QuadContainerAddSprite(m_ItemsQuadContainerIndex, 20.f * ScaleX);

	IGraphics::CQuadItem Brick(0, 0, 16.0f, 16.0f);
	m_DoorHeadOffset = Graphics()->QuadContainerAddQuads(m_ItemsQuadContainerIndex, &Brick, 1);

	Graphics()->QuadContainerUpload(m_ItemsQuadContainerIndex);
}

void CItems::ReconstructSmokeTrail(const CProjectileData *pCurrent, int DestroyTick)
{
	bool LocalPlayerInGame = false;

	if(GameClient()->m_Snap.m_pLocalInfo)
		LocalPlayerInGame = GameClient()->m_aClients[GameClient()->m_Snap.m_pLocalInfo->m_ClientId].m_Team != TEAM_SPECTATORS;
	if(!GameClient()->AntiPingGunfire() || !LocalPlayerInGame)
		return;

	int PredictionTick = Client()->GetPredictionTick();

	if(PredictionTick == pCurrent->m_StartTick)
		return;

	// get positions
	float Curvature = 0;
	float Speed = 0;
	const CTuningParams *pTuning = GameClient()->GetTuning(pCurrent->m_TuneZone);

	if(pCurrent->m_Type == WEAPON_GRENADE)
	{
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
	}
	else if(pCurrent->m_Type == WEAPON_SHOTGUN)
	{
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
	}
	else if(pCurrent->m_Type == WEAPON_GUN)
	{
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
	}

	float Pt = ((float)(PredictionTick - pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
	if(Pt < 0)
		return; // projectile haven't been shot yet

	float Gt = (Client()->PrevGameTick(g_Config.m_ClDummy) - pCurrent->m_StartTick) / (float)Client()->GameTickSpeed() + Client()->GameTickTime(g_Config.m_ClDummy);

	// EClient: as solid as the tee that fired it, bystanders in local practice included
	float Alpha = (pCurrent->m_ExtraInfo && pCurrent->m_Owner >= 0) ? GameClient()->TeeRenderAlpha(pCurrent->m_Owner) : 1.f;

	float T = Pt;
	if(DestroyTick >= 0)
		T = std::min(Pt, ((float)(DestroyTick - 1 - pCurrent->m_StartTick) + Client()->PredIntraGameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed());

	float MinTrailSpan = 0.4f * ((pCurrent->m_Type == WEAPON_GRENADE) ? 0.5f : 0.25f);
	float Step = std::max(Client()->FrameTimeAverage(), (pCurrent->m_Type == WEAPON_GRENADE) ? 0.02f : 0.01f);
	for(int i = 1 + (int)(Gt / Step); i < (int)(T / Step); i++)
	{
		float t = Step * (float)i + 0.4f * Step * random_float(-0.5f, 0.5f);
		vec2 Pos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, t);
		vec2 PrevPos = CalcPos(pCurrent->m_StartPos, pCurrent->m_StartVel, Curvature, Speed, t - 0.001f);
		vec2 Vel = Pos - PrevPos;
		float TimePassed = Pt - t;
		if(Pt - MinTrailSpan > 0.01f)
			TimePassed = std::min(TimePassed, (TimePassed - MinTrailSpan) / (Pt - MinTrailSpan) * (MinTrailSpan * 0.5f) + MinTrailSpan);
		// add particle for this projectile
		if(pCurrent->m_Type == WEAPON_GRENADE)
			GameClient()->m_Effects.SmokeTrail(Pos, Vel * -1, Alpha, TimePassed);
		else
			GameClient()->m_Effects.BulletTrail(Pos, Alpha, TimePassed);
	}
}

static bool InterpolateCosmetic(int PrevFlags, int Flags)
{
	// Offsets and world positions can't be mixed
	return !(Flags & COSMETIC_FLAG_NO_INTERPOLATION) && !((PrevFlags ^ Flags) & COSMETIC_FLAG_ANCHORED);
}

void CItems::RenderCosmeticLaser(const CNetObj_CosmeticLaser *pPrev, const CNetObj_CosmeticLaser *pCurrent)
{
	if(!InterpolateCosmetic(pPrev->m_Flags, pCurrent->m_Flags))
		pPrev = pCurrent;

	const int Flags = pCurrent->m_Flags;
	const bool Anchored = Flags & COSMETIC_FLAG_ANCHORED;
	const int Owner = pCurrent->m_Owner;
	if(Owner >= 0 && Anchored)
	{
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[Owner];
		if(!ClientData.m_Active || !ClientData.m_RenderInfo.Valid())
			return;
		if(!GameClient()->m_Snap.m_aCharacters[Owner].m_Active)
			return;
	}

	const float IntraTick = Client()->IntraGameTick(g_Config.m_ClDummy);

	vec2 PrevFrom = vec2(pPrev->m_FromX, pPrev->m_FromY);
	vec2 PrevTo = vec2(pPrev->m_ToX, pPrev->m_ToY);
	vec2 CurFrom = vec2(pCurrent->m_FromX, pCurrent->m_FromY);
	vec2 CurTo = vec2(pCurrent->m_ToX, pCurrent->m_ToY);

	vec2 From = mix(PrevFrom, CurFrom, IntraTick);
	vec2 To = mix(PrevTo, CurTo, IntraTick);

	if(Anchored && Owner >= 0 && GameClient()->m_aClients[Owner].m_Team != TEAM_SPECTATORS)
	{
		const vec2 AnchorPos = GameClient()->m_aClients[Owner].m_RenderPos;
		From += AnchorPos;
		To += AnchorPos;
	}

	int Type = std::clamp(pCurrent->m_Type, -1, NUM_LASERTYPES - 1);
	int ColorIn;
	int ColorOut;
	switch(Type)
	{
	case LASERTYPE_RIFLE:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
		break;
	case LASERTYPE_SHOTGUN:
		ColorOut = g_Config.m_ClLaserShotgunOutlineColor;
		ColorIn = g_Config.m_ClLaserShotgunInnerColor;
		break;
	case LASERTYPE_DOOR:
		ColorOut = g_Config.m_ClLaserDoorOutlineColor;
		ColorIn = g_Config.m_ClLaserDoorInnerColor;
		break;
	case LASERTYPE_FREEZE:
		ColorOut = g_Config.m_ClLaserFreezeOutlineColor;
		ColorIn = g_Config.m_ClLaserFreezeInnerColor;
		break;
	case LASERTYPE_DRAGGER:
		ColorOut = g_Config.m_ClLaserDraggerOutlineColor;
		ColorIn = g_Config.m_ClLaserDraggerInnerColor;
		break;
	case LASERTYPE_GUN:
	case LASERTYPE_PLASMA:
	default:
		ColorOut = g_Config.m_ClLaserRifleOutlineColor;
		ColorIn = g_Config.m_ClLaserRifleInnerColor;
		break;
	}

	float Alpha = pCurrent->m_Alpha * 0.01f;
	if(pCurrent->m_Alpha == -1)
		Alpha = GameClient()->TeeRenderAlpha(Owner); // EClient
	// EClient: the server hung this off a tee, so it is as solid as that tee is. While practicing
	// that tee is the see-through one, and the cosmetic has to go with it.
	Alpha *= GameClient()->m_LocalPractice.ServerEntityAlpha(Owner);

	if(Alpha <= 0)
		return; // Invisible

	const ColorRGBA OuterColor = color_cast<ColorRGBA>(ColorHSLA(ColorOut).WithAlpha(Alpha));
	const ColorRGBA InnerColor = color_cast<ColorRGBA>(ColorHSLA(ColorIn).WithAlpha(Alpha));

	float TicksHead = Client()->GameTick(g_Config.m_ClDummy) + IntraTick;
	float Len = distance(To, From);

	if(Len > 0)
	{
		vec2 Dir = normalize_pre_length(To - From, Len);
		float Thickness = (8 - pCurrent->m_TickOffset) * 0.125f;
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();

		Graphics()->SetColor(OuterColor);
		vec2 Out = vec2(Dir.y, -Dir.x) * (7.0f * Thickness);

		IGraphics::CFreeformItem Freeform(
			From - Out, From + Out,
			To - Out, To + Out);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		Out = vec2(Dir.y, -Dir.x) * (5.0f * Thickness);
		vec2 ExtraOutlinePos = Dir;
		vec2 ExtraOutlineFrom = Type == LASERTYPE_DOOR ? vec2(0, 0) : Dir;
		Graphics()->SetColor(InnerColor);

		Freeform = IGraphics::CFreeformItem(
			From - Out + ExtraOutlineFrom, From + Out + ExtraOutlineFrom,
			To - Out - ExtraOutlinePos, To + Out - ExtraOutlinePos);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);

		Graphics()->QuadsEnd();
	}

	auto RenderHead = [&](vec2 Pos) {
		if(Type == LASERTYPE_DOOR && !g_Config.m_ClRevertDoorDesign) // EClient
		{
			Graphics()->TextureClear();
			Graphics()->QuadsSetRotation(0);
			Graphics()->SetColor(OuterColor);
			Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 8.0f, Pos.y - 8.0f);
			Graphics()->SetColor(InnerColor);
			Graphics()->RenderQuadContainerEx(m_ItemsQuadContainerIndex, m_DoorHeadOffset, 1, Pos.x - 6.0f, Pos.y - 6.0f, 6.f / 8.f, 6.f / 8.f);
		}
		else if(Type == LASERTYPE_DRAGGER)
		{
			Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpritePulley);
			for(int Inner = 0; Inner < 2; ++Inner)
			{
				Graphics()->SetColor(Inner ? InnerColor : OuterColor);

				float Size = Inner ? 4.f / 5.f : 1.f;

				if(Len > 0)
				{
					Graphics()->QuadsSetRotation(0);
					Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, Pos.x, Pos.y, Size, Size);
				}

				Size = Inner ? 0.75f - 1.f / 5.f : 0.75f;
				for(int Orb = 0; Orb < 3; ++Orb)
				{
					vec2 Offset(10.f, 0);
					Offset = rotate(Offset, Orb * 120 + TicksHead);
					Graphics()->QuadsSetRotation(TicksHead + Orb * pi * 2.f / 3.f);
					Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_PulleyHeadOffset, Pos.x + Offset.x, Pos.y + Offset.y, Size, Size);
				}
			}
		}
		else if(Type == LASERTYPE_FREEZE)
		{
			float Pulsation = 6.f / 5.f + 1.f / 10.f * std::sin(TicksHead / 2.f);
			float Angle = angle(Pos - From);
			Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteHectagon);
			Graphics()->QuadsSetRotation(Angle);
			Graphics()->SetColor(OuterColor);
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, 6.f / 5.f * Pulsation, 6.f / 5.f * Pulsation);
			Graphics()->TextureSet(GameClient()->m_ExtrasSkin.m_SpriteParticleSnowflake);
			Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_FreezeHeadOffset, Pos.x, Pos.y, Pulsation, Pulsation);
		}
		else
		{
			int CurParticle = (int)TicksHead % 3;
			Graphics()->TextureSet(GameClient()->m_ParticlesSkin.m_aSpriteParticleSplat[CurParticle]);
			Graphics()->QuadsSetRotation((int)TicksHead);
			Graphics()->SetColor(OuterColor);
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y);
			Graphics()->SetColor(InnerColor);
			Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aParticleSplatOffset[CurParticle], Pos.x, Pos.y, 20.f / 24.f, 20.f / 24.f);
		}
	};

	const bool FromHead = Flags & COSMETIC_LASER_FLAG_FROM_HEAD;
	const bool ToHead = Flags & COSMETIC_LASER_FLAG_TO_HEAD;

	if(From == To && (FromHead || ToHead))
	{
		RenderHead(From);
	}
	else
	{
		if(FromHead)
			RenderHead(From);
		if(ToHead)
			RenderHead(To);
	}
}
void CItems::RenderCosmeticPickup(const CNetObj_CosmeticPickup *pPrev, const CNetObj_CosmeticPickup *pCurrent)
{
	if(!InterpolateCosmetic(pPrev->m_Flags, pCurrent->m_Flags))
		pPrev = pCurrent;

	const int Flags = pCurrent->m_Flags;
	const bool Anchored = Flags & COSMETIC_FLAG_ANCHORED;
	const int Owner = pCurrent->m_Owner;
	if(Owner >= 0 && Anchored)
	{
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[Owner];
		if(!ClientData.m_Active || !ClientData.m_RenderInfo.Valid())
			return;
		if(!GameClient()->m_Snap.m_aCharacters[Owner].m_Active)
			return;
	}

	int CurWeapon = std::clamp(pCurrent->m_Subtype, 0, NUM_WEAPONS - 1);
	int QuadOffset = 2;
	const float IntraTick = Client()->IntraGameTick(g_Config.m_ClDummy);

	vec2 PrevPos = vec2(pPrev->m_X, pPrev->m_Y);
	vec2 CurPos = vec2(pCurrent->m_X, pCurrent->m_Y);
	vec2 Pos = mix(PrevPos, CurPos, IntraTick);

	if(Anchored && Owner >= 0 && GameClient()->m_aClients[Owner].m_Team != TEAM_SPECTATORS)
		Pos += GameClient()->m_aClients[Owner].m_RenderPos;

	if(pCurrent->m_Type == POWERUP_HEALTH)
	{
		QuadOffset = m_PickupHealthOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupHealth);
	}
	else if(pCurrent->m_Type == POWERUP_ARMOR)
	{
		QuadOffset = m_PickupArmorOffset;
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupArmor);
	}
	else if(pCurrent->m_Type == POWERUP_WEAPON)
	{
		QuadOffset = m_aPickupWeaponOffset[CurWeapon];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeapons[CurWeapon]);
	}
	else if(pCurrent->m_Type == POWERUP_NINJA)
	{
		QuadOffset = m_PickupNinjaOffset;
		//if(Flags & PICKUPFLAG_ROTATE)
		//	GameClient()->m_Effects.PowerupShine(Pos, vec2(18, 96), 1.0f);
		//else
		//	GameClient()->m_Effects.PowerupShine(Pos, vec2(96, 18), 1.0f);

		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpritePickupNinja);
	}
	else if(pCurrent->m_Type >= POWERUP_ARMOR_SHOTGUN && pCurrent->m_Type <= POWERUP_ARMOR_LASER)
	{
		QuadOffset = m_aPickupWeaponArmorOffset[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN];
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeaponArmor[pCurrent->m_Type - POWERUP_ARMOR_SHOTGUN]);
	}
	Graphics()->QuadsSetRotation(0);

	float Alpha = pCurrent->m_Alpha * 0.01f;
	if(pCurrent->m_Alpha == -1)
		Alpha = GameClient()->TeeRenderAlpha(Owner); // EClient
	// EClient: the server hung this off a tee, so it is as solid as that tee is. While practicing
	// that tee is the see-through one, and the cosmetic has to go with it.
	Alpha *= GameClient()->m_LocalPractice.ServerEntityAlpha(Owner);

	if(Alpha <= 0)
		return; // Invisible

	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);

	vec2 Scale = vec2(1, 1);
	if(Flags & COSMETIC_FLAG_XFLIP)
		Scale.x = -Scale.x;

	int Rotation = pCurrent->m_Rotation;

	Graphics()->QuadsSetRotation(Rotation * (pi / 180));

	static float s_Time = 0.0f;
	static float s_LastLocalTime = LocalTime();
	float Offset = Pos.y / 32.0f + Pos.x / 32.0f;
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		const IDemoPlayer::CInfo *pInfo = DemoPlayer()->BaseInfo();
		if(!pInfo->m_Paused)
			s_Time += (LocalTime() - s_LastLocalTime) * pInfo->m_Speed;
	}
	else
	{
		if(GameClient()->m_Snap.m_pGameInfoObj && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
			s_Time += LocalTime() - s_LastLocalTime;
	}
	Pos += direction(s_Time * 2.0f + Offset) * 2.5f;
	s_LastLocalTime = LocalTime();

	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, QuadOffset, Pos.x, Pos.y, Scale.x, Scale.y);
	Graphics()->QuadsSetRotation(0);
}

void CItems::RenderCosmeticProjectile(const CNetObj_CosmeticProjectile *pPrev, const CNetObj_CosmeticProjectile *pCurrent)
{
	if(!InterpolateCosmetic(pPrev->m_Flags, pCurrent->m_Flags))
		pPrev = pCurrent;

	const int Flags = pCurrent->m_Flags;
	const bool Anchored = Flags & COSMETIC_FLAG_ANCHORED;
	const int Owner = pCurrent->m_Owner;
	if(Owner >= 0 && Anchored)
	{
		const CGameClient::CClientData &ClientData = GameClient()->m_aClients[Owner];
		if(!ClientData.m_Active || !ClientData.m_RenderInfo.Valid())
			return;
		if(!GameClient()->m_Snap.m_aCharacters[Owner].m_Active)
			return;
	}

	int CurWeapon = std::clamp(pCurrent->m_Type, 0, NUM_WEAPONS - 1);
	const float IntraTick = Client()->IntraGameTick(g_Config.m_ClDummy);

	vec2 PrevPos = vec2(pPrev->m_X, pPrev->m_Y);
	vec2 CurPos = vec2(pCurrent->m_X, pCurrent->m_Y);

	if(Anchored && Owner >= 0 && GameClient()->m_aClients[Owner].m_Team != TEAM_SPECTATORS)
	{
		const vec2 AnchorPos = GameClient()->m_aClients[Owner].m_RenderPos;
		PrevPos += AnchorPos;
		CurPos += AnchorPos;
	}

	vec2 Pos = mix(PrevPos, CurPos, IntraTick);
	vec2 Vel = CurPos - PrevPos;

	float Alpha = pCurrent->m_Alpha * 0.01f;
	if(pCurrent->m_Alpha == -1)
		Alpha = GameClient()->TeeRenderAlpha(Owner); // EClient
	// EClient: the server hung this off a tee, so it is as solid as that tee is. While practicing
	// that tee is the see-through one, and the cosmetic has to go with it.
	Alpha *= GameClient()->m_LocalPractice.ServerEntityAlpha(Owner);

	if(Alpha <= 0)
		return; // Invisible

	if(CurWeapon == WEAPON_GRENADE)
		GameClient()->m_Effects.SmokeTrail(Pos, Vel * -1, Alpha, 0.0f);
	else
		GameClient()->m_Effects.BulletTrail(Pos, Alpha, 0.0f);

	if(!GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon].IsValid())
		return;

	vec2 Scale = vec2(1, 1);
	if(Flags & COSMETIC_FLAG_XFLIP)
		Scale.x = -Scale.x;

	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon]);
	Graphics()->QuadsSetRotation(pCurrent->m_Rotation * (pi / 180));
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	Graphics()->RenderQuadContainerAsSprite(m_ItemsQuadContainerIndex, m_aProjectileOffset[CurWeapon], Pos.x, Pos.y, Scale.x, Scale.y);
	Graphics()->QuadsSetRotation(0);
}
