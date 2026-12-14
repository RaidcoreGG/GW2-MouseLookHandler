///----------------------------------------------------------------------------------------------------
/// Copyright (c) Raidcore.GG - All rights reserved.
///
/// Name         :  Addon.cpp
/// Description  :  Addon entry point and implementation.
/// Authors      :  K. Bieniek
///----------------------------------------------------------------------------------------------------

#include "Addon.h"

#include <windows.h>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <dxgi.h>

#include "imgui/imgui.h"
#include "imgui_extensions.h"

#include "nlohmann/json.hpp"
using json = nlohmann::json;

#include "mumble/Mumble.h"
#include "RTAPI/RTAPI.hpp"
#include "Version.h"
#include "Remote.h"
#include "Util/Strings.h"
#include "Util/Inputs.h"

extern "C" __declspec(dllexport) AddonDefinition_t* GetAddonDef()
{
	static AddonDefinition_t s_AddonDef{
		0x09872345,
		NEXUS_API_VERSION,
		ADDON_NAME,
		AddonVersion_t {
			V_MAJOR,
			V_MINOR,
			V_BUILD,
			V_REVISION
		},
		"Raidcore",
		"Automatically toggles action cam while moving.",
		Addon::Load,
		Addon::Unload,
		AF_None,

		UP_GitHub,
		REMOTE_URL
	};

	return &s_AddonDef;
}

namespace Config
{
	bool       ResetToCenter      = false;
	bool       EnableWhileMoving  = true;
	bool       EnableInCombat     = false;
	bool       EnableOnMount      = false;

	bool       RedirectLMB        = false;
	EGameBinds RedirectLMB_Target = (EGameBinds)0;

	bool       RedirectRMB        = false;
	EGameBinds RedirectRMB_Target = (EGameBinds)0;
}

namespace Addon
{
	static std::mutex           s_Mutex; /* For settings. */
	static AddonAPI_t*            s_APIDefs      = nullptr;

	static NexusLinkData_t*       s_NexusLink    = nullptr;
	static Mumble::Data*        s_MumbleLink   = nullptr;

	static HWND                 s_WindowHandle = nullptr;

	void Load(AddonAPI_t* aApi)
	{
		s_APIDefs = aApi;
		ImGui::SetCurrentContext((ImGuiContext*)s_APIDefs->ImguiContext);
		ImGui::SetAllocatorFunctions((void* (*)(size_t, void*))s_APIDefs->ImguiMalloc, (void(*)(void*, void*))s_APIDefs->ImguiFree); // on imgui 1.80+

		s_NexusLink  = (NexusLinkData_t*)      s_APIDefs->DataLink_Get("DL_NEXUS_LINK");
		s_MumbleLink = (Mumble::Data*)       s_APIDefs->DataLink_Get("DL_MUMBLE_LINK");

		s_APIDefs->GUI_Register(RT_PreRender, PreRender);
		s_APIDefs->GUI_Register(RT_OptionsRender, RenderOptions);

		s_APIDefs->WndProc_Register(WndProc);

		IDXGISwapChain* swapchain = (IDXGISwapChain*)s_APIDefs->SwapChain;
		DXGI_SWAP_CHAIN_DESC desc{};
		swapchain->GetDesc(&desc);
		s_WindowHandle = desc.OutputWindow;

		LoadSettings();
	}

	void Unload()
	{
		s_APIDefs->WndProc_Deregister(WndProc);

		s_APIDefs->GUI_Deregister(PreRender);
		s_APIDefs->GUI_Deregister(RenderOptions);
	}

	UINT WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		//                      ui is ticking           && cursor not visible
		bool cursorControlled = s_NexusLink->IsGameplay && Inputs::IsCursorHidden();

		if (!cursorControlled)
		{
			return 1;
		}

		if (Config::RedirectLMB)
		{
			switch (uMsg)
			{
				case WM_LBUTTONDBLCLK:
				case WM_LBUTTONDOWN:
				{
					s_APIDefs->GameBinds_Press(Config::RedirectLMB_Target);
					return 0;
				}
				case WM_LBUTTONUP:
				{
					s_APIDefs->GameBinds_Release(Config::RedirectLMB_Target);

					/* Releases should always be passed on. */
					return 1;
				}
			}
		}

		if (Config::RedirectRMB)
		{
			switch (uMsg)
			{
				case WM_RBUTTONDBLCLK:
				case WM_RBUTTONDOWN:
				{
					s_APIDefs->GameBinds_Press(Config::RedirectRMB_Target);
					return 0;
				}
				case WM_RBUTTONUP:
				{
					s_APIDefs->GameBinds_Release(Config::RedirectRMB_Target);

					/* Releases should always be passed on. */
					return 1;
				}
			}
		}

		return 1;
	}

	void PreRender()
	{
		static bool s_CursorWasHidden = false;
		static bool s_WasActive = false;

		/* Do not evaluate state changes while not in gameplay. */
		if (!s_NexusLink->IsGameplay)
		{
			return;
		}

		/* Do not evaluate state changes while map is open. */
		if (s_MumbleLink->Context.IsMapOpen)
		{
			return;
		}

		bool shouldActivate = false;

		if (Config::ResetToCenter && s_CursorWasHidden && !Inputs::IsCursorHidden() && s_NexusLink->IsCameraMoving)
		{
			RECT rect{};
			GetWindowRect(s_WindowHandle, &rect);
			SetCursorPos((rect.right - rect.left) / 2, (rect.bottom - rect.top) / 2);
		}

		s_CursorWasHidden = Inputs::IsCursorHidden();

		if (Config::EnableWhileMoving && s_NexusLink->IsMoving)
		{
			shouldActivate = true;
		}
		if (Config::EnableInCombat && s_MumbleLink->Context.IsInCombat)
		{
			shouldActivate = true;
		}
		if (Config::EnableOnMount && s_MumbleLink->Context.MountIndex != Mumble::EMountIndex::None)
		{
			shouldActivate = true;
		}

		//                      ui is ticking           && cursor not visible
		bool cursorControlled = s_NexusLink->IsGameplay && Inputs::IsCursorHidden();

		//  is active        && should be active
		if (cursorControlled && shouldActivate)
		{
			/* nop */
		}
		//       not active        && should be active
		else if (!cursorControlled && shouldActivate)
		{
			if (s_WasActive) // must be manual override
			{
				/* nop */
			}
			else
			{
				s_APIDefs->GameBinds_InvokeAsync(GB_CameraActionMode, 0);
				s_WasActive = shouldActivate;
			}
		}
		//       is active        && should not be active
		else if (cursorControlled && !shouldActivate)
		{
			if (s_WasActive)
			{
				s_APIDefs->GameBinds_InvokeAsync(GB_CameraActionMode, 0);
				s_WasActive = shouldActivate;
			}
			else
			{
				/* not sure if this is reachable */
			}
		}
		//       not active        && should not be active
		else if (!cursorControlled && !shouldActivate)
		{
			/* nop */
		}
	}

	void GbSelectable(EGameBinds* aTarget, const char* aLabel, EGameBinds aGameBind)
	{
		bool isBound = s_APIDefs->GameBinds_IsBound(aGameBind);

		if (!isBound)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, (ImVec4)ImColor(255, 255, 0, 255));
		}

		if (ImGui::Selectable((s_APIDefs->Localization_Translate(aLabel) + ("##" + std::to_string(aGameBind))).c_str()))
		{
			*aTarget = aGameBind;
			SaveSettings();
		}

		if (!isBound)
		{
			ImGui::PopStyleColor();
			ImGui::TooltipGeneric("Bind this Game InputBind via the Nexus options in order to be able to use it.\nIt must match the game.");
		}
	}

	std::string GameBindToString(EGameBinds aGameBind)
	{
		static std::map<EGameBinds, std::string> s_LUT =
		{
			// Movement
			{ GB_MoveForward, "((MoveForward))" },
			{ GB_MoveBackward, "((MoveBackward))" },
			{ GB_MoveLeft, "((MoveLeft))" },
			{ GB_MoveRight, "((MoveRight))" },
			{ GB_MoveTurnLeft, "((MoveTurnLeft))" },
			{ GB_MoveTurnRight, "((MoveTurnRight))" },
			{ GB_MoveDodge, "((MoveDodge))" },
			{ GB_MoveAutoRun, "((MoveAutoRun))" },
			{ GB_MoveWalk, "((MoveWalk))" },
			{ GB_MoveJump_SwimUp_FlyUp, "((MoveJump))"},
			{ GB_MoveSwimDown_FlyDown, "((MoveSwimDown))" },
			{ GB_MoveAboutFace, "((MoveAboutFace))" },

			// Skills
			{ GB_SkillWeaponSwap, "((SkillWeaponSwap))" },
			{ GB_SkillWeapon1, "((SkillWeapon1))" },
			{ GB_SkillWeapon2, "((SkillWeapon2))" },
			{ GB_SkillWeapon3, "((SkillWeapon3))" },
			{ GB_SkillWeapon4, "((SkillWeapon4))" },
			{ GB_SkillWeapon5, "((SkillWeapon5))" },
			{ GB_SkillHeal, "((SkillHeal))" },
			{ GB_SkillUtility1, "((SkillUtility1))" },
			{ GB_SkillUtility2, "((SkillUtility2))" },
			{ GB_SkillUtility3, "((SkillUtility3))" },
			{ GB_SkillElite, "((SkillElite))" },
			{ GB_SkillProfession1, "((SkillProfession1))" },
			{ GB_SkillProfession2, "((SkillProfession2))" },
			{ GB_SkillProfession3, "((SkillProfession3))" },
			{ GB_SkillProfession4, "((SkillProfession4))" },
			{ GB_SkillProfession5, "((SkillProfession5))" },
			{ GB_SkillProfession6, "((SkillProfession6))" },
			{ GB_SkillProfession7, "((SkillProfession7))" },
			{ GB_SkillSpecialAction, "((SkillSpecialAction))" },

			// Targeting
			{ GB_TargetAlert, "((TargetAlert))" },
			{ GB_TargetCall, "((TargetCall))" },
			{ GB_TargetTake, "((TargetTake))" },
			{ GB_TargetCallLocal, "((TargetCallLocal))" },
			{ GB_TargetTakeLocal, "((TargetTakeLocal))" },
			{ GB_TargetEnemyNearest, "((TargetEnemyNearest))" },
			{ GB_TargetEnemyNext, "((TargetEnemyNext))" },
			{ GB_TargetEnemyPrev, "((TargetEnemyPrev))" },
			{ GB_TargetAllyNearest, "((TargetAllyNearest))" },
			{ GB_TargetAllyNext, "((TargetAllyNext))" },
			{ GB_TargetAllyPrev, "((TargetAllyPrev))" },
			{ GB_TargetLock, "((TargetLock))" },
			{ GB_TargetSnapGroundTarget, "((TargetSnapGroundTarget))" },
			{ GB_TargetSnapGroundTargetToggle, "((TargetSnapGroundTargetToggle))" },
			{ GB_TargetAutoTargetingDisable, "((TargetAutoTargetingDisable))" },
			{ GB_TargetAutoTargetingToggle, "((TargetAutoTargetingToggle))" },
			{ GB_TargetAllyTargetingMode, "((TargetAllyTargetingMode))" },
			{ GB_TargetAllyTargetingModeToggle, "((TargetAllyTargetingModeToggle))" },

			// UI Binds
			{ GB_UiCommerce, "((UiCommerce))" }, // TradingPost
			{ GB_UiContacts, "((UiContacts))" },
			{ GB_UiGuild, "((UiGuild))" },
			{ GB_UiHero, "((UiHero))" },
			{ GB_UiInventory, "((UiInventory))" },
			{ GB_UiKennel, "((UiKennel))" }, // Pets
			{ GB_UiLogout, "((UiLogout))" },
			{ GB_UiMail, "((UiMail))" },
			{ GB_UiOptions, "((UiOptions))" },
			{ GB_UiParty, "((UiParty))" },
			{ GB_UiPvp, "((UiPvp))" },
			{ GB_UiPvpBuild, "((UiPvpBuild))" },
			{ GB_UiScoreboard, "((UiScoreboard))" },
			{ GB_UiSeasonalObjectivesShop, "((UiSeasonalObjectivesShop))" }, // Wizard's Vault
			{ GB_UiInformation, "((UiInformation))" },
			{ GB_UiChatToggle, "((UiChatToggle))" },
			{ GB_UiChatCommand, "((UiChatCommand))" },
			{ GB_UiChatFocus, "((UiChatFocus))" },
			{ GB_UiChatReply, "((UiChatReply))" },
			{ GB_UiToggle, "((UiToggle))" },
			{ GB_UiSquadBroadcastChatToggle, "((UiSquadBroadcastChatToggle))" },
			{ GB_UiSquadBroadcastChatCommand, "((UiSquadBroadcastChatCommand))" },
			{ GB_UiSquadBroadcastChatFocus, "((UiSquadBroadcastChatFocus))" },

			// Camera
			{ GB_CameraFree, "((CameraFree))" },
			{ GB_CameraZoomIn, "((CameraZoomIn))" },
			{ GB_CameraZoomOut, "((CameraZoomOut))" },
			{ GB_CameraReverse, "((CameraReverse))" },
			{ GB_CameraActionMode, "((CameraActionMode))" },
			{ GB_CameraActionModeDisable, "((CameraActionModeDisable))" },

			// Screenshots
			{ GB_ScreenshotNormal, "((ScreenshotNormal))" },
			{ GB_ScreenshotStereoscopic, "((ScreenshotStereoscopic))" },

			// Map
			{ GB_MapToggle, "((MapToggle))" },
			{ GB_MapFocusPlayer, "((MapFocusPlayer))" },
			{ GB_MapFloorDown, "((MapFloorDown))" },
			{ GB_MapFloorUp, "((MapFloorUp))" },
			{ GB_MapZoomIn, "((MapZoomIn))" },
			{ GB_MapZoomOut, "((MapZoomOut))" },

			// Mounts
			{ GB_SpumoniToggle, "((SpumoniToggle))" },
			{ GB_SpumoniMovement, "((SpumoniMovement))" },
			{ GB_SpumoniSecondaryMovement, "((SpumoniSecondaryMovement))" },
			{ GB_SpumoniMAM01, "((SpumoniMAM01))" }, // Raptor
			{ GB_SpumoniMAM02, "((SpumoniMAM02))" }, // Springer
			{ GB_SpumoniMAM03, "((SpumoniMAM03))" }, // Skimmer
			{ GB_SpumoniMAM04, "((SpumoniMAM04))" }, // Jackal
			{ GB_SpumoniMAM05, "((SpumoniMAM05))" }, // Griffon
			{ GB_SpumoniMAM06, "((SpumoniMAM06))" }, // RollerBeetle
			{ GB_SpumoniMAM07, "((SpumoniMAM07))" }, // Warclaw
			{ GB_SpumoniMAM08, "((SpumoniMAM08))" }, // Skyscale
			{ GB_SpumoniMAM09, "((SpumoniMAM09))" }, // SiegeTurtle

			// Spectator Binds
			{ GB_SpectatorNearestFixed, "((SpectatorNearestFixed))" },
			{ GB_SpectatorNearestPlayer, "((SpectatorNearestPlayer))" },
			{ GB_SpectatorPlayerRed1, "((SpectatorPlayerRed1))" },
			{ GB_SpectatorPlayerRed2, "((SpectatorPlayerRed2))" },
			{ GB_SpectatorPlayerRed3, "((SpectatorPlayerRed3))" },
			{ GB_SpectatorPlayerRed4, "((SpectatorPlayerRed4))" },
			{ GB_SpectatorPlayerRed5, "((SpectatorPlayerRed5))" },
			{ GB_SpectatorPlayerBlue1, "((SpectatorPlayerBlue1))" },
			{ GB_SpectatorPlayerBlue2, "((SpectatorPlayerBlue2))" },
			{ GB_SpectatorPlayerBlue3, "((SpectatorPlayerBlue3))" },
			{ GB_SpectatorPlayerBlue4, "((SpectatorPlayerBlue4))" },
			{ GB_SpectatorPlayerBlue5, "((SpectatorPlayerBlue5))" },
			{ GB_SpectatorFreeCamera, "((SpectatorFreeCamera))" },
			{ GB_SpectatorFreeCameraMode, "((SpectatorFreeCameraMode))" },
			{ GB_SpectatorFreeMoveForward, "((SpectatorFreeMoveForward))" },
			{ GB_SpectatorFreeMoveBackward, "((SpectatorFreeMoveBackward))" },
			{ GB_SpectatorFreeMoveLeft, "((SpectatorFreeMoveLeft))" },
			{ GB_SpectatorFreeMoveRight, "((SpectatorFreeMoveRight))" },
			{ GB_SpectatorFreeMoveUp, "((SpectatorFreeMoveUp))" },
			{ GB_SpectatorFreeMoveDown, "((SpectatorFreeMoveDown))" },

			// Squad Markers
			{ GB_SquadMarkerPlaceWorld1, "((SquadMarkerPlaceWorld1))" }, // Arrow
			{ GB_SquadMarkerPlaceWorld2, "((SquadMarkerPlaceWorld2))" }, // Circle
			{ GB_SquadMarkerPlaceWorld3, "((SquadMarkerPlaceWorld3))" }, // Heart
			{ GB_SquadMarkerPlaceWorld4, "((SquadMarkerPlaceWorld4))" }, // Square
			{ GB_SquadMarkerPlaceWorld5, "((SquadMarkerPlaceWorld5))" }, // Star
			{ GB_SquadMarkerPlaceWorld6, "((SquadMarkerPlaceWorld6))" }, // Swirl
			{ GB_SquadMarkerPlaceWorld7, "((SquadMarkerPlaceWorld7))" }, // Triangle
			{ GB_SquadMarkerPlaceWorld8, "((SquadMarkerPlaceWorld8))" }, // Cross
			{ GB_SquadMarkerClearAllWorld, "((SquadMarkerClearAllWorld))" },
			{ GB_SquadMarkerSetAgent1, "((SquadMarkerSetAgent1))" }, // Arrow
			{ GB_SquadMarkerSetAgent2, "((SquadMarkerSetAgent2))" }, // Circle
			{ GB_SquadMarkerSetAgent3, "((SquadMarkerSetAgent3))" }, // Heart
			{ GB_SquadMarkerSetAgent4, "((SquadMarkerSetAgent4))" }, // Square
			{ GB_SquadMarkerSetAgent5, "((SquadMarkerSetAgent5))" }, // Star
			{ GB_SquadMarkerSetAgent6, "((SquadMarkerSetAgent6))" }, // Swirl
			{ GB_SquadMarkerSetAgent7, "((SquadMarkerSetAgent7))" }, // Triangle
			{ GB_SquadMarkerSetAgent8, "((SquadMarkerSetAgent8))" }, // Cross
			{ GB_SquadMarkerClearAllAgent, "((SquadMarkerClearAllAgent))" },

			// Mastery Skills
			{ GB_MasteryAccess, "((MasteryAccess))" },
			{ GB_MasteryAccess01, "((MasteryAccess01))" }, // Fishing
			{ GB_MasteryAccess02, "((MasteryAccess02))" }, // Skiff
			{ GB_MasteryAccess03, "((MasteryAccess03))" }, // Jade Bot Waypoint
			{ GB_MasteryAccess04, "((MasteryAccess04))" }, // Rift Scan
			{ GB_MasteryAccess05, "((MasteryAccess05))" }, // Skyscale
			{ GB_MasteryAccess06, "((MasteryAccess06))" }, // Homestead Doorway

			// Miscellaneous Binds
			{ GB_MiscAoELoot, "((MiscAoELoot))" },
			{ GB_MiscInteract, "((MiscInteract))" },
			{ GB_MiscShowEnemies, "((MiscShowEnemies))" },
			{ GB_MiscShowAllies, "((MiscShowAllies))" },
			{ GB_MiscCombatStance, "((MiscCombatStance))" }, // Stow/Draw
			{ GB_MiscToggleLanguage, "((MiscToggleLanguage))" },
			{ GB_MiscTogglePetCombat, "((MiscTogglePetCombat))" },
			{ GB_MiscToggleFullScreen, "((MiscToggleFullScreen))" },
			{ GB_MiscToggleDecorationMode, "((MiscToggleDecorationMode))" }, // Decoration Mode

			// Toys/Novelties
			{ GB_ToyUseDefault, "((ToyUseDefault))" },
			{ GB_ToyUseSlot1, "((ToyUseSlot1))" }, // Chair
			{ GB_ToyUseSlot2, "((ToyUseSlot2))" }, // Instrument
			{ GB_ToyUseSlot3, "((ToyUseSlot3))" }, // Held Item
			{ GB_ToyUseSlot4, "((ToyUseSlot4))" }, // Toy
			{ GB_ToyUseSlot5, "((ToyUseSlot5))" }, // Tonic
			//ToyUseSlot6 unused

			// Build Templates
			{ GB_Loadout1, "((Loadout1))" },
			{ GB_Loadout2, "((Loadout2))" },
			{ GB_Loadout3, "((Loadout3))" },
			{ GB_Loadout4, "((Loadout4))" },
			{ GB_Loadout5, "((Loadout5))" },
			{ GB_Loadout6, "((Loadout6))" },
			{ GB_Loadout7, "((Loadout7))" },
			{ GB_Loadout8, "((Loadout8))" },
			{ GB_Loadout9, "((Loadout9))" },

			// Equipment Templates
			{ GB_GearLoadout1, "((GearLoadout1))" },
			{ GB_GearLoadout2, "((GearLoadout2))" },
			{ GB_GearLoadout3, "((GearLoadout3))" },
			{ GB_GearLoadout4, "((GearLoadout4))" },
			{ GB_GearLoadout5, "((GearLoadout5))" },
			{ GB_GearLoadout6, "((GearLoadout6))" },
			{ GB_GearLoadout7, "((GearLoadout7))" },
			{ GB_GearLoadout8, "((GearLoadout8))" },
			{ GB_GearLoadout9, "((GearLoadout9))" }
		};

		return s_LUT[aGameBind];
	}

	void GbSelector(const char* aIdentifier, EGameBinds* aTarget)
	{
		if (ImGui::BeginCombo(aIdentifier, s_APIDefs->Localization_Translate(GameBindToString(*aTarget).c_str())))
		{
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Movement))")))
			{
				GbSelectable(aTarget, "((MoveForward))", GB_MoveForward);
				GbSelectable(aTarget, "((MoveBackward))", GB_MoveBackward);
				GbSelectable(aTarget, "((MoveLeft))", GB_MoveLeft);
				GbSelectable(aTarget, "((MoveRight))", GB_MoveRight);
				GbSelectable(aTarget, "((MoveTurnLeft))", GB_MoveTurnLeft);
				GbSelectable(aTarget, "((MoveTurnRight))", GB_MoveTurnRight);
				GbSelectable(aTarget, "((MoveDodge))", GB_MoveDodge);
				GbSelectable(aTarget, "((MoveAutoRun))", GB_MoveAutoRun);
				GbSelectable(aTarget, "((MoveWalk))", GB_MoveWalk);
				GbSelectable(aTarget, "((MoveJump))", GB_MoveJump_SwimUp_FlyUp);
				GbSelectable(aTarget, "((MoveSwimDown))", GB_MoveSwimDown_FlyDown);
				GbSelectable(aTarget, "((MoveAboutFace))", GB_MoveAboutFace);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Skills))")))
			{
				GbSelectable(aTarget, "((SkillWeaponSwap))", GB_SkillWeaponSwap);
				GbSelectable(aTarget, "((SkillWeapon1))", GB_SkillWeapon1);
				GbSelectable(aTarget, "((SkillWeapon2))", GB_SkillWeapon2);
				GbSelectable(aTarget, "((SkillWeapon3))", GB_SkillWeapon3);
				GbSelectable(aTarget, "((SkillWeapon4))", GB_SkillWeapon4);
				GbSelectable(aTarget, "((SkillWeapon5))", GB_SkillWeapon5);
				GbSelectable(aTarget, "((SkillHeal))", GB_SkillHeal);
				GbSelectable(aTarget, "((SkillUtility1))", GB_SkillUtility1);
				GbSelectable(aTarget, "((SkillUtility2))", GB_SkillUtility2);
				GbSelectable(aTarget, "((SkillUtility3))", GB_SkillUtility3);
				GbSelectable(aTarget, "((SkillElite))", GB_SkillElite);
				GbSelectable(aTarget, "((SkillProfession1))", GB_SkillProfession1);
				GbSelectable(aTarget, "((SkillProfession2))", GB_SkillProfession2);
				GbSelectable(aTarget, "((SkillProfession3))", GB_SkillProfession3);
				GbSelectable(aTarget, "((SkillProfession4))", GB_SkillProfession4);
				GbSelectable(aTarget, "((SkillProfession5))", GB_SkillProfession5);
				GbSelectable(aTarget, "((SkillProfession6))", GB_SkillProfession6);
				GbSelectable(aTarget, "((SkillProfession7))", GB_SkillProfession7);
				GbSelectable(aTarget, "((SkillSpecialAction))", GB_SkillSpecialAction);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Targeting))")))
			{
				GbSelectable(aTarget, "((TargetAlert))", GB_TargetAlert);
				GbSelectable(aTarget, "((TargetCall))", GB_TargetCall);
				GbSelectable(aTarget, "((TargetTake))", GB_TargetTake);
				GbSelectable(aTarget, "((TargetCallLocal))", GB_TargetCallLocal);
				GbSelectable(aTarget, "((TargetTakeLocal))", GB_TargetTakeLocal);
				GbSelectable(aTarget, "((TargetEnemyNearest))", GB_TargetEnemyNearest);
				GbSelectable(aTarget, "((TargetEnemyNext))", GB_TargetEnemyNext);
				GbSelectable(aTarget, "((TargetEnemyPrev))", GB_TargetEnemyPrev);
				GbSelectable(aTarget, "((TargetAllyNearest))", GB_TargetAllyNearest);
				GbSelectable(aTarget, "((TargetAllyNext))", GB_TargetAllyNext);
				GbSelectable(aTarget, "((TargetAllyPrev))", GB_TargetAllyPrev);
				GbSelectable(aTarget, "((TargetLock))", GB_TargetLock);
				GbSelectable(aTarget, "((TargetSnapGroundTarget))", GB_TargetSnapGroundTarget);
				GbSelectable(aTarget, "((TargetSnapGroundTargetToggle))", GB_TargetSnapGroundTargetToggle);
				GbSelectable(aTarget, "((TargetAutoTargetingDisable))", GB_TargetAutoTargetingDisable);
				GbSelectable(aTarget, "((TargetAutoTargetingToggle))", GB_TargetAutoTargetingToggle);
				GbSelectable(aTarget, "((TargetAllyTargetingMode))", GB_TargetAllyTargetingMode);
				GbSelectable(aTarget, "((TargetAllyTargetingModeToggle))", GB_TargetAllyTargetingModeToggle);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((User Interface))")))
			{
				GbSelectable(aTarget, "((UiCommerce))", GB_UiCommerce);
				GbSelectable(aTarget, "((UiContacts))", GB_UiContacts);
				GbSelectable(aTarget, "((UiGuild))", GB_UiGuild);
				GbSelectable(aTarget, "((UiHero))", GB_UiHero);
				GbSelectable(aTarget, "((UiInventory))", GB_UiInventory);
				GbSelectable(aTarget, "((UiKennel))", GB_UiKennel);
				GbSelectable(aTarget, "((UiLogout))", GB_UiLogout);
				GbSelectable(aTarget, "((UiMail))", GB_UiMail);
				GbSelectable(aTarget, "((UiOptions))", GB_UiOptions);
				GbSelectable(aTarget, "((UiParty))", GB_UiParty);
				GbSelectable(aTarget, "((UiPvp))", GB_UiPvp);
				GbSelectable(aTarget, "((UiPvpBuild))", GB_UiPvpBuild);
				GbSelectable(aTarget, "((UiScoreboard))", GB_UiScoreboard);
				GbSelectable(aTarget, "((UiSeasonalObjectivesShop))", GB_UiSeasonalObjectivesShop);
				GbSelectable(aTarget, "((UiInformation))", GB_UiInformation);
				GbSelectable(aTarget, "((UiChatToggle))", GB_UiChatToggle);
				GbSelectable(aTarget, "((UiChatCommand))", GB_UiChatCommand);
				GbSelectable(aTarget, "((UiChatFocus))", GB_UiChatFocus);
				GbSelectable(aTarget, "((UiChatReply))", GB_UiChatReply);
				GbSelectable(aTarget, "((UiToggle))", GB_UiToggle);
				GbSelectable(aTarget, "((UiSquadBroadcastChatToggle))", GB_UiSquadBroadcastChatToggle);
				GbSelectable(aTarget, "((UiSquadBroadcastChatCommand))", GB_UiSquadBroadcastChatCommand);
				GbSelectable(aTarget, "((UiSquadBroadcastChatFocus))", GB_UiSquadBroadcastChatFocus);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Camera))")))
			{
				GbSelectable(aTarget, "((CameraFree))", GB_CameraFree);
				GbSelectable(aTarget, "((CameraZoomIn))", GB_CameraZoomIn);
				GbSelectable(aTarget, "((CameraZoomOut))", GB_CameraZoomOut);
				GbSelectable(aTarget, "((CameraReverse))", GB_CameraReverse);
				GbSelectable(aTarget, "((CameraActionMode))", GB_CameraActionMode);
				GbSelectable(aTarget, "((CameraActionModeDisable))", GB_CameraActionModeDisable);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Screenshot))")))
			{
				GbSelectable(aTarget, "((ScreenshotNormal))", GB_ScreenshotNormal);
				GbSelectable(aTarget, "((ScreenshotStereoscopic))", GB_ScreenshotStereoscopic);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Map))")))
			{
				GbSelectable(aTarget, "((MapToggle))", GB_MapToggle);
				GbSelectable(aTarget, "((MapFocusPlayer))", GB_MapFocusPlayer);
				GbSelectable(aTarget, "((MapFloorDown))", GB_MapFloorDown);
				GbSelectable(aTarget, "((MapFloorUp))", GB_MapFloorUp);
				GbSelectable(aTarget, "((MapZoomIn))", GB_MapZoomIn);
				GbSelectable(aTarget, "((MapZoomOut))", GB_MapZoomOut);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Mounts))")))
			{
				GbSelectable(aTarget, "((SpumoniToggle))", GB_SpumoniToggle);
				GbSelectable(aTarget, "((SpumoniMovement))", GB_SpumoniMovement);
				GbSelectable(aTarget, "((SpumoniSecondaryMovement))", GB_SpumoniSecondaryMovement);
				GbSelectable(aTarget, "((SpumoniMAM01))", GB_SpumoniMAM01);
				GbSelectable(aTarget, "((SpumoniMAM02))", GB_SpumoniMAM02);
				GbSelectable(aTarget, "((SpumoniMAM03))", GB_SpumoniMAM03);
				GbSelectable(aTarget, "((SpumoniMAM04))", GB_SpumoniMAM04);
				GbSelectable(aTarget, "((SpumoniMAM05))", GB_SpumoniMAM05);
				GbSelectable(aTarget, "((SpumoniMAM06))", GB_SpumoniMAM06);
				GbSelectable(aTarget, "((SpumoniMAM07))", GB_SpumoniMAM07);
				GbSelectable(aTarget, "((SpumoniMAM08))", GB_SpumoniMAM08);
				GbSelectable(aTarget, "((SpumoniMAM09))", GB_SpumoniMAM09);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Spectators))")))
			{
				GbSelectable(aTarget, "((SpectatorNearestFixed))", GB_SpectatorNearestFixed);
				GbSelectable(aTarget, "((SpectatorNearestPlayer))", GB_SpectatorNearestPlayer);
				GbSelectable(aTarget, "((SpectatorPlayerRed1))", GB_SpectatorPlayerRed1);
				GbSelectable(aTarget, "((SpectatorPlayerRed2))", GB_SpectatorPlayerRed2);
				GbSelectable(aTarget, "((SpectatorPlayerRed3))", GB_SpectatorPlayerRed3);
				GbSelectable(aTarget, "((SpectatorPlayerRed4))", GB_SpectatorPlayerRed4);
				GbSelectable(aTarget, "((SpectatorPlayerRed5))", GB_SpectatorPlayerRed5);
				GbSelectable(aTarget, "((SpectatorPlayerBlue1))", GB_SpectatorPlayerBlue1);
				GbSelectable(aTarget, "((SpectatorPlayerBlue2))", GB_SpectatorPlayerBlue2);
				GbSelectable(aTarget, "((SpectatorPlayerBlue3))", GB_SpectatorPlayerBlue3);
				GbSelectable(aTarget, "((SpectatorPlayerBlue4))", GB_SpectatorPlayerBlue4);
				GbSelectable(aTarget, "((SpectatorPlayerBlue5))", GB_SpectatorPlayerBlue5);
				GbSelectable(aTarget, "((SpectatorFreeCamera))", GB_SpectatorFreeCamera);
				GbSelectable(aTarget, "((SpectatorFreeCameraMode))", GB_SpectatorFreeCameraMode);
				GbSelectable(aTarget, "((SpectatorFreeMoveForward))", GB_SpectatorFreeMoveForward);
				GbSelectable(aTarget, "((SpectatorFreeMoveBackward))", GB_SpectatorFreeMoveBackward);
				GbSelectable(aTarget, "((SpectatorFreeMoveLeft))", GB_SpectatorFreeMoveLeft);
				GbSelectable(aTarget, "((SpectatorFreeMoveRight))", GB_SpectatorFreeMoveRight);
				GbSelectable(aTarget, "((SpectatorFreeMoveUp))", GB_SpectatorFreeMoveUp);
				GbSelectable(aTarget, "((SpectatorFreeMoveDown))", GB_SpectatorFreeMoveDown);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Squad))")))
			{
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld1))", GB_SquadMarkerPlaceWorld1);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld2))", GB_SquadMarkerPlaceWorld2);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld3))", GB_SquadMarkerPlaceWorld3);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld4))", GB_SquadMarkerPlaceWorld4);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld5))", GB_SquadMarkerPlaceWorld5);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld6))", GB_SquadMarkerPlaceWorld6);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld7))", GB_SquadMarkerPlaceWorld7);
				GbSelectable(aTarget, "((SquadMarkerPlaceWorld8))", GB_SquadMarkerPlaceWorld8);
				GbSelectable(aTarget, "((SquadMarkerClearAllWorld))", GB_SquadMarkerClearAllWorld);
				GbSelectable(aTarget, "((SquadMarkerSetAgent1))", GB_SquadMarkerSetAgent1);
				GbSelectable(aTarget, "((SquadMarkerSetAgent2))", GB_SquadMarkerSetAgent2);
				GbSelectable(aTarget, "((SquadMarkerSetAgent3))", GB_SquadMarkerSetAgent3);
				GbSelectable(aTarget, "((SquadMarkerSetAgent4))", GB_SquadMarkerSetAgent4);
				GbSelectable(aTarget, "((SquadMarkerSetAgent5))", GB_SquadMarkerSetAgent5);
				GbSelectable(aTarget, "((SquadMarkerSetAgent6))", GB_SquadMarkerSetAgent6);
				GbSelectable(aTarget, "((SquadMarkerSetAgent7))", GB_SquadMarkerSetAgent7);
				GbSelectable(aTarget, "((SquadMarkerSetAgent8))", GB_SquadMarkerSetAgent8);
				GbSelectable(aTarget, "((SquadMarkerClearAllAgent))", GB_SquadMarkerClearAllAgent);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Mastery Skills))")))
			{
				GbSelectable(aTarget, "((MasteryAccess))", GB_MasteryAccess);
				GbSelectable(aTarget, "((MasteryAccess01))", GB_MasteryAccess01);
				GbSelectable(aTarget, "((MasteryAccess02))", GB_MasteryAccess02);
				GbSelectable(aTarget, "((MasteryAccess03))", GB_MasteryAccess03);
				GbSelectable(aTarget, "((MasteryAccess04))", GB_MasteryAccess04);
				GbSelectable(aTarget, "((MasteryAccess05))", GB_MasteryAccess05);
				GbSelectable(aTarget, "((MasteryAccess06))", GB_MasteryAccess06);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Miscellaneous))")))
			{
				GbSelectable(aTarget, "((MiscAoELoot))", GB_MiscAoELoot);
				GbSelectable(aTarget, "((MiscInteract))", GB_MiscInteract);
				GbSelectable(aTarget, "((MiscShowEnemies))", GB_MiscShowEnemies);
				GbSelectable(aTarget, "((MiscShowAllies))", GB_MiscShowAllies);
				GbSelectable(aTarget, "((MiscCombatStance))", GB_MiscCombatStance);
				GbSelectable(aTarget, "((MiscToggleLanguage))", GB_MiscToggleLanguage);
				GbSelectable(aTarget, "((MiscTogglePetCombat))", GB_MiscTogglePetCombat);
				GbSelectable(aTarget, "((MiscToggleFullScreen))", GB_MiscToggleFullScreen);
				GbSelectable(aTarget, "((MiscToggleDecorationMode))", GB_MiscToggleDecorationMode);
				GbSelectable(aTarget, "((ToyUseDefault))", GB_ToyUseDefault);
				GbSelectable(aTarget, "((ToyUseSlot1))", GB_ToyUseSlot1);
				GbSelectable(aTarget, "((ToyUseSlot2))", GB_ToyUseSlot2);
				GbSelectable(aTarget, "((ToyUseSlot3))", GB_ToyUseSlot3);
				GbSelectable(aTarget, "((ToyUseSlot4))", GB_ToyUseSlot4);
				GbSelectable(aTarget, "((ToyUseSlot5))", GB_ToyUseSlot5);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu(s_APIDefs->Localization_Translate("((Templates))")))
			{
				GbSelectable(aTarget, "((Loadout1))", GB_Loadout1);
				GbSelectable(aTarget, "((Loadout2))", GB_Loadout2);
				GbSelectable(aTarget, "((Loadout3))", GB_Loadout3);
				GbSelectable(aTarget, "((Loadout4))", GB_Loadout4);
				GbSelectable(aTarget, "((Loadout5))", GB_Loadout5);
				GbSelectable(aTarget, "((Loadout6))", GB_Loadout6);
				GbSelectable(aTarget, "((Loadout7))", GB_Loadout7);
				GbSelectable(aTarget, "((Loadout8))", GB_Loadout8);
				GbSelectable(aTarget, "((Loadout9))", GB_Loadout9);
				GbSelectable(aTarget, "((GearLoadout1))", GB_GearLoadout1);
				GbSelectable(aTarget, "((GearLoadout2))", GB_GearLoadout2);
				GbSelectable(aTarget, "((GearLoadout3))", GB_GearLoadout3);
				GbSelectable(aTarget, "((GearLoadout4))", GB_GearLoadout4);
				GbSelectable(aTarget, "((GearLoadout5))", GB_GearLoadout5);
				GbSelectable(aTarget, "((GearLoadout6))", GB_GearLoadout6);
				GbSelectable(aTarget, "((GearLoadout7))", GB_GearLoadout7);
				GbSelectable(aTarget, "((GearLoadout8))", GB_GearLoadout8);
				GbSelectable(aTarget, "((GearLoadout9))", GB_GearLoadout9);
				ImGui::EndMenu();
			}
			ImGui::EndCombo();
		}
	}

	void RenderOptions()
	{
		if (!s_APIDefs->GameBinds_IsBound(GB_CameraActionMode))
		{
			ImGui::TextColored(ImVec4(1.f, 1.f, 0.f, 1.f), "\"Toggle Action Camera\" not bound within Nexus.");
			ImGui::TextColored(ImVec4(1.f, 1.f, 0.f, 1.f), "You can bind it from Keybinds -> Guild Wars 2. It should match your bind in game.");
		}

		ImGui::Text("UI/UX");
		if (ImGui::Checkbox("Reset Cursor to Center after Action Cam", &Config::ResetToCenter))
		{
			SaveSettings();
		}

		ImGui::Text("Activation");
		if (ImGui::Checkbox("Enable while moving", &Config::EnableWhileMoving))
		{
			SaveSettings();
		}

		if (ImGui::Checkbox("Enable in combat", &Config::EnableInCombat))
		{
			SaveSettings();
		}

		if (ImGui::Checkbox("Enable while mounted", &Config::EnableOnMount))
		{
			SaveSettings();
		}

		ImGui::Text("Redirect Input");
		if (ImGui::Checkbox("Redirect Left-Click while action cam is active", &Config::RedirectLMB))
		{

			SaveSettings();
		}
		if (Config::RedirectLMB)
		{
			ImGui::Text("Left-Click Action:");
			ImGui::SameLine();
			GbSelector("##RedirectLMBTarget", &Config::RedirectLMB_Target);
		}
		if (ImGui::Checkbox("Redirect Right-Click while action cam is active", &Config::RedirectRMB))
		{
			SaveSettings();
		}
		if (Config::RedirectRMB)
		{
			ImGui::Text("Right-Click Action:");
			ImGui::SameLine();
			GbSelector("##RedirectRMBTarget", &Config::RedirectRMB_Target);
		}
	}

	void LoadSettings()
	{
		std::filesystem::path path = s_APIDefs->Paths_GetAddonDirectory(ADDON_NAME"/settings.json");

		if (!std::filesystem::exists(s_APIDefs->Paths_GetAddonDirectory(ADDON_NAME)))
		{
			std::filesystem::create_directory(s_APIDefs->Paths_GetAddonDirectory(ADDON_NAME));
		}

		if (!std::filesystem::exists(s_APIDefs->Paths_GetAddonDirectory(ADDON_NAME"/settings.json")))
		{
			return;
		}

		json settings = json::object();

		try
		{
			std::ifstream file(path);
			settings = json::parse(file);
			file.close();
		}
		catch (json::parse_error& ex)
		{
			s_APIDefs->Log(LOGL_WARNING, ADDON_NAME, String::Format("Settings.json could not be parsed. Error: %s", ex.what()).c_str());
		}
		catch (...)
		{
			s_APIDefs->Log(LOGL_WARNING, ADDON_NAME, "Error reading settings.");
		}

		const std::lock_guard<std::mutex> lock(s_Mutex);

		if (settings.is_null())
		{
			return;
		}

		if ((!settings["LC_KEY"].is_null() && settings["LC_KEY"].get<int>() > 0) ||
			(!settings["RC_KEY"].is_null() && settings["RC_KEY"].get<int>() > 0))
		{
			/* If the old redirect was being used, show a migration notification. */
			s_APIDefs->GUI_SendAlert("MouseLookHandler has reset your redirected keybinds.\nReview your settings.");
		}

		Config::ResetToCenter      = settings.value("RESET_CURSOR_CENTER",        false        );
		Config::EnableWhileMoving  = settings.value("ENABLE_WHILE_MOVING",        true         );
		Config::EnableInCombat     = settings.value("ENABLE_DURING_COMBAT",       false        );
		Config::EnableOnMount      = settings.value("ENABLE_ON_MOUNT",            false        );

		Config::RedirectLMB        = settings.value("REDIRECT_LEFTCLICK",         false        );
		Config::RedirectLMB_Target = settings.value("REDIRECT_LEFTCLICK_TARGET",  (EGameBinds)0);

		Config::RedirectRMB        = settings.value("REDIRECT_RIGHTCLICK",        false        );
		Config::RedirectRMB_Target = settings.value("REDIRECT_RIGHTCLICK_TARGET", (EGameBinds)0);
	}

	void SaveSettings()
	{
		std::filesystem::path path = s_APIDefs->Paths_GetAddonDirectory(ADDON_NAME "/settings.json");

		json settings = json::object();

		const std::lock_guard<std::mutex> lock(s_Mutex);

		settings["RESET_CURSOR_CENTER"]        = Config::ResetToCenter;
		settings["ENABLE_WHILE_MOVING"]        = Config::EnableWhileMoving;
		settings["ENABLE_DURING_COMBAT"]       = Config::EnableInCombat;
		settings["ENABLE_ON_MOUNT"]            = Config::EnableOnMount;

		settings["REDIRECT_LEFTCLICK"]         = Config::RedirectLMB;
		settings["REDIRECT_LEFTCLICK_TARGET"]  = Config::RedirectLMB_Target;

		settings["REDIRECT_RIGHTCLICK"]        = Config::RedirectRMB;
		settings["REDIRECT_RIGHTCLICK_TARGET"] = Config::RedirectRMB_Target;

		try
		{
			std::ofstream file(path);
			file << settings.dump(1, '\t') << std::endl;
			file.close();
		}
		catch (...)
		{
			s_APIDefs->Log(LOGL_WARNING, ADDON_NAME, "Error writing settings.");
		}
	}
}
