/*
 * Worlds of Ultima Traditional Chinese High-Res Localization
 * DOSBox-X Native Semantic Hook + FreeType High-Res Overlay Compositor
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "wou_zh.h"
#include "wou_zh_core.h"

#include "bios.h"
#include "cpu.h"
#include "dos_inc.h"
#include "logging.h"
#include "mem.h"
#include "mouse.h"
#include "regs.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <imm.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(C_SDL2)
#include <SDL.h>
#endif
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

bool g_wou_zh_hooks_active = false;
extern int user_cursor_x, user_cursor_y;
extern int user_cursor_sw, user_cursor_sh;

namespace {

using namespace wou_zh;

/* ============================================================================
 * 1. FreeType High-Res Glyph Cache (supports 2x 640x400 and 4x 1280x800)
 * ============================================================================ */

struct CachedGlyph {
    bool valid = false;
    int width = 0;
    int height = 0;
    int left = 0;
    int top = 0;
    int advance_px = 0;
    std::vector<uint8_t> alpha; /* width * height grayscale alpha */
};

class FreeTypeFontCache {
public:
    ~FreeTypeFontCache() { Shutdown(); }

    bool Init(const std::string &font_path, bool bold_weight = false) {
        Shutdown();
        if (font_path.empty()) return false;
        if (FT_Init_FreeType(&lib_) != 0) {
            lib_ = nullptr;
            return false;
        }
        if (FT_New_Face(lib_, font_path.c_str(), 0, &face_) != 0) {
            FT_Done_FreeType(lib_);
            lib_ = nullptr;
            face_ = nullptr;
            return false;
        }
        FT_Select_Charmap(face_, FT_ENCODING_UNICODE);
        is_vf_bold_ = false;
        if (bold_weight && FT_HAS_MULTIPLE_MASTERS(face_)) {
            FT_MM_Var *mm = nullptr;
            if (FT_Get_MM_Var(face_, &mm) == 0 && mm) {
                std::vector<FT_Fixed> coords(mm->num_axis);
                bool found_wght = false;
                for (FT_UInt i = 0; i < mm->num_axis; ++i) {
                    coords[i] = mm->axis[i].def;
                    if (mm->axis[i].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
                        FT_Fixed target = FT_Fixed(700) << 16;
                        if (target < mm->axis[i].minimum) target = mm->axis[i].minimum;
                        if (target > mm->axis[i].maximum) target = mm->axis[i].maximum;
                        coords[i] = target;
                        found_wght = true;
                    }
                }
                if (found_wght && FT_Set_Var_Design_Coordinates(face_, mm->num_axis, coords.data()) == 0) {
                    is_vf_bold_ = true;
                }
                FT_Done_MM_Var(lib_, mm);
            }
        }
        font_path_ = font_path;
        ready_ = true;
        return true;
    }

    bool IsVfBold() const { return is_vf_bold_; }

    void Shutdown() {
        cache_.clear();
        if (face_) {
            FT_Done_Face(face_);
            face_ = nullptr;
        }
        if (lib_) {
            FT_Done_FreeType(lib_);
            lib_ = nullptr;
        }
        cur_px_size_ = 0;
        ready_ = false;
    }

    bool IsReady() const { return ready_; }

    bool SetPixelSize(int px_size) {
        if (!ready_ || px_size <= 0) return false;
        if (cur_px_size_ == px_size) return true;
        if (FT_Set_Pixel_Sizes(face_, 0, FT_UInt(px_size)) != 0) return false;
        cur_px_size_ = px_size;
        return true;
    }

    const CachedGlyph &GetGlyph(int px_size, uint32_t cp) {
        static const CachedGlyph kInvalid{};
        if (!SetPixelSize(px_size)) return kInvalid;

        uint64_t key = (uint64_t(uint32_t(px_size)) << 32) | uint64_t(cp);
        auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;

        CachedGlyph g;
        FT_UInt gidx = FT_Get_Char_Index(face_, FT_ULong(cp));
        if (gidx == 0 && cp != ' ') {
            g.valid = false;
            return cache_.emplace(key, std::move(g)).first->second;
        }
        if (FT_Load_Glyph(face_, gidx, FT_LOAD_DEFAULT | FT_LOAD_TARGET_NORMAL) != 0) {
            g.valid = false;
            return cache_.emplace(key, std::move(g)).first->second;
        }
        if (FT_Render_Glyph(face_->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            g.valid = false;
            return cache_.emplace(key, std::move(g)).first->second;
        }

        const FT_GlyphSlot slot = face_->glyph;
        const FT_Bitmap &bm = slot->bitmap;
        g.valid = true;
        g.width = int(bm.width);
        g.height = int(bm.rows);
        g.left = slot->bitmap_left;
        g.top = slot->bitmap_top;
        g.advance_px = int((slot->advance.x + 32) >> 6);
        if (g.advance_px <= 0) g.advance_px = std::max(1, px_size / 2);

        if (g.width > 0 && g.height > 0 && bm.buffer) {
            g.alpha.resize(size_t(g.width) * size_t(g.height));
            for (int row = 0; row < g.height; ++row) {
                const uint8_t *src = bm.buffer + row * bm.pitch;
                std::memcpy(g.alpha.data() + size_t(row) * size_t(g.width), src, size_t(g.width));
            }
        }
        return cache_.emplace(key, std::move(g)).first->second;
    }

    GlyphMeasurer MakeMeasurer(int px_size) {
        return [this, px_size](uint32_t cp) -> GlyphMetrics {
            const CachedGlyph &g = GetGlyph(px_size, cp);
            return {g.advance_px, g.valid};
        };
    }

private:
    FT_Library lib_ = nullptr;
    FT_Face face_ = nullptr;
    std::string font_path_;
    int cur_px_size_ = 0;
    bool ready_ = false;
    bool is_vf_bold_ = false;
    std::unordered_map<uint64_t, CachedGlyph> cache_;
};

/* ============================================================================
 * 2. SE / MD Profile Tables (P1-verified offsets only)
 * ============================================================================ */

struct GameAdapterProfile {
    std::string game_id;
    std::string profile_id;
    std::string exe_sha256;
    bool has_vroomm = false;

    uint16_t dgroup_delta = 0;
    uint16_t far_data_delta = 0;
    uint16_t con_delta = 0;
    uint16_t obj_delta = 0;
    uint16_t stat_delta = 0;
    uint16_t talkdr_delta = 0;     /* SE resident talkdr */
    uint16_t stub_talkdr_delta = 0;/* MD resident VROOMM stub */

    /* Resident console.c offsets */
    uint16_t off_CON_DrawCharCb = 0;
    uint16_t off_CON_ScrollUpCb = 0;
    uint16_t off_CON_prompt = 0;
    uint16_t off_CON_EchoChar = 0;
    uint16_t off_CON_gets = 0;
    uint16_t off_CON_putch0 = 0;
    uint16_t off_CON_putch = 0;
    uint16_t off_CON_printf = 0;

    /* Resident object.c / status.c / talkdr offsets */
    uint16_t off_GetObjectString = 0;
    uint16_t off_STAT_ShowParty = 0;
    uint16_t off_STAT_ShowPortrait = 0;
    uint16_t off_STAT_ShowInventory = 0;
    uint16_t off_TalkDriver = 0;   /* SE resident offset OR MD stub entry offset */

    /* Resident DGROUP variable offsets */
    uint16_t ds_CurClip = 0;
    uint16_t ds_TextWindows = 0;
    uint16_t ds_IsInConversation = 0;
    uint16_t ds_TalkBuf = 0;
    uint16_t ds_VarInt = 0;
    uint16_t ds_VarStr = 0;
    uint16_t ds_LinesBeforeMore = 0;
    uint16_t ds_TalkNpcs = 0;
    uint16_t ds_Talk_PC = 0;
    uint16_t ds_InGetString = 0;
    uint16_t ds_MouseOn = 0;
    uint16_t ds_Mouse = 0;
    uint16_t ds_MouseMode = 0;
    uint16_t ds_StatusDisplay = 0;
    uint16_t ds_PendingCommand = 0;
    uint16_t ds_SelectMode = 0;
    uint16_t ds_AllowMouseMov = 0;
    uint16_t ds_SoundFlag = 0;
    uint16_t ds_MusicAdapter = 0;
    uint16_t ds_MapX = 0;
    uint16_t ds_MapY = 0;
    uint16_t ds_MapZ = 0;
    uint16_t ds_ObjStatus = 0;
    uint16_t ds_NPCStatus = 0;
    uint16_t ds_ObjPos = 0;
    uint16_t ds_ObjShapeType = 0;
    uint16_t ds_InvenSlotObj = 0;
    uint16_t ds_InCombat = 0;
    uint16_t ds_StatusMember = 0;
    uint16_t ds_Party = 0;
    uint16_t ds_PartySize = 0;
    uint16_t ds_Active = 0;
    uint16_t ds_SoloMember = 0;
    uint16_t ds_ColorRed = 0;
    uint16_t ds_ColorText = 0;
    uint16_t ds_ColorPrompt = 0;
    /* Verified cheat/debug DGROUP offsets (SE/MD decompiled BSS.ASM & gamestat.c) */
    uint16_t ds_TalkFlags = 0;
    uint16_t ds_AvatarNotSolid = 0;
    uint16_t ds_HitPoints = 0;
    uint16_t ds_STREN = 0;
    uint16_t ds_DEXTE = 0;
    uint16_t ds_INTEL = 0;
    uint16_t ds_ExpPoints = 0;
    uint16_t ds_Talents = 0;   /* MD only: struct tTalents Talents[16] */
    uint16_t ds_Level = 0;
    uint16_t ds_GameFlags = 0; /* MD only: bit 0x10 = in dream */
    /* Verified Hover Tooltip, Party HUD, Weight & Clock DGROUP offsets (SE/MD decomp) */
    uint16_t ds_Names = 0;          /* char[16][14] party names */
    uint16_t ds_Amount = 0;         /* uint16_t[] low=quantity, high=quality */
    uint16_t ds_BaseTile = 0;       /* uint16_t far *BaseTile */
    uint16_t ds_OrigShapeType = 0;  /* uint16_t far *OrigShapeType */
    uint16_t ds_Equipment = 0;      /* int16_t[8] equipped paperdoll slots */
    uint16_t ds_InvenOwner = 0;     /* int16_t NPC or container shown in 4x4 grid */
    uint16_t ds_WeightEquip = 0;    /* int16_t equipped weight in tenths */
    uint16_t ds_WeightInven = 0;    /* int16_t carried inventory weight in tenths */
    uint16_t ds_AreaX = 0;          /* int16_t 40x40 loaded area X */
    uint16_t ds_AreaY = 0;          /* int16_t 40x40 loaded area Y */
    uint16_t ds_Link = 0;           /* int16_t[] object link chain */
    uint16_t ds_MapObjPtr = 0;      /* int16_t[40][40] map head obj per tile */
    uint16_t ds_Time_M = 0;         /* uint8_t minute */
    uint16_t ds_Time_H = 0;         /* uint8_t hour */
    uint16_t ds_Date_D = 0;         /* uint8_t day */
    uint16_t ds_Date_M = 0;         /* uint8_t month */
    uint16_t ds_PartyListTop = 0;   /* uint8_t MD party list scroll top */
    uint16_t ds_TypeWeight = 0;     /* uint8_t far *TypeWeight (tenths of stones) */
    uint16_t ds_StatusDirty = 0;    /* uint8_t StatusDirty (triggers RefreshStatus) */
    uint16_t ds_TileFlag = 0;       /* uint8_t far *TileFlag (0x40=DoubleV, 0x80=DoubleH) */
    uint16_t ds_TileFlag2 = 0;      /* uint8_t far *TileFlag2 (0x10=IsTileIg) */
    uint16_t ds_NPCFlag = 0;        /* uint8_t far *NPCFlag (bits 0..2 = 8-way facing dir 0..7) */
    uint16_t ds_VisibilityDirty = 0;/* int16 VisibilityDirty (forces DisplayTick map redraw) */
    uint16_t ds_NPCComMode = 0;     /* uint8_t far *NPCComMode (2=CMND, 4=RANGE, 6=WILD, 7=FLEE, 8=CLOSE/ATTK) */
    uint16_t ds_NPCMode = 0;        /* uint8_t far *NPCMode (live combat AI mode) */
    uint16_t ds_FreeObjHead = 0;    /* int16_t FreeObjHead (0x101..0xBFF free list head) */
    uint16_t ds_FreeObjCount = 0;   /* int16_t FreeObjCount */
};

GameAdapterProfile MakeSeProfile() {
    GameAdapterProfile p;
    p.game_id = "se";
    p.profile_id = "se-gog-game-1.6";
    p.exe_sha256 = "19d1b76efdd14b70122d99b74243e37456602a34f8123644a37c2f0ef0ff2122";
    p.has_vroomm = false;

    p.dgroup_delta = 0x2FA6;
    p.far_data_delta = 0x2F65;
    p.con_delta = 0x05D0;
    p.obj_delta = 0x0A5D;
    p.stat_delta = 0x0E13;
    p.talkdr_delta = 0x0F8D;

    p.off_CON_DrawCharCb = 0x028B;
    p.off_CON_ScrollUpCb = 0x02FD;
    p.off_CON_prompt = 0x0E2D;
    p.off_CON_EchoChar = 0x0F0E;
    p.off_CON_gets = 0x2494;
    p.off_CON_putch0 = 0x264F;
    p.off_CON_putch = 0x2B58;
    p.off_CON_printf = 0x2DB9;

    p.off_GetObjectString = 0x3A76;
    p.off_STAT_ShowParty = 0x000A;
    p.off_STAT_ShowPortrait = 0x0254;
    p.off_STAT_ShowInventory = 0x0EC8;
    p.off_TalkDriver = 0x20C8;

    p.ds_CurClip = 0x03EC;
    p.ds_TextWindows = 0xB644;
    p.ds_IsInConversation = 0x0A39;
    p.ds_TalkBuf = 0x6EF8;
    p.ds_VarInt = 0xB5FA;
    p.ds_VarStr = 0xB66E;
    p.ds_LinesBeforeMore = 0xB6B6;
    p.ds_TalkNpcs = 0xE682;
    p.ds_Talk_PC = 0xE6EC;
    p.ds_InGetString = 0x03AD;
    p.ds_MouseOn = 0x00D8;
    p.ds_Mouse = 0x3E9C;
    p.ds_MouseMode = 0x03CB;
    p.ds_StatusDisplay = 0x03CD;
    p.ds_PendingCommand = 0x03CF;
    p.ds_SelectMode = 0x03A4;
    p.ds_AllowMouseMov = 0x03D1;
    p.ds_SoundFlag = 0x2810;
    p.ds_MusicAdapter = 0x00D4;
    p.ds_MapX = 0x27F4;
    p.ds_MapY = 0x27F6;
    p.ds_MapZ = 0x27F8;
    p.ds_ObjStatus = 0x329C;
    p.ds_NPCStatus = 0x6CF0;
    p.ds_ObjPos = 0x78E4;
    p.ds_ObjShapeType = 0x9CFA;
    p.ds_InvenSlotObj = 0xE628;
    p.ds_InCombat = 0x2860;
    p.ds_StatusMember = 0x03C5;
    p.ds_Party = 0x4EDA;
    p.ds_PartySize = 0x9CF6;
    p.ds_Active = 0x27F2;
    p.ds_SoloMember = 0x2861;
    p.ds_ColorRed = 0x24D8;
    p.ds_ColorText = 0x24E6;
    p.ds_ColorPrompt = 0x24F0;
    p.ds_TalkFlags = 0x6EFC;      /* D_6EFC: TalkFlags[256] */
    p.ds_AvatarNotSolid = 0x2846; /* SpeakGargish (int16): 1 = walk through walls */
    p.ds_HitPoints = 0x6DF4;      /* D_6DF4: HitPoints[256] */
    p.ds_STREN = 0x53E8;          /* D_53E8: STREN[256] */
    p.ds_DEXTE = 0x4606;          /* D_4606: DEXTE[256] */
    p.ds_INTEL = 0x7644;          /* D_7644: INTEL[256] */
    p.ds_ExpPoints = 0x51E4;      /* D_51E4: uint16 ExpPoints[256] */
    p.ds_Talents = 0;
    p.ds_Level = 0x4EEC;          /* D_4EEC: unsigned char far *Level */
    p.ds_GameFlags = 0;
    p.ds_Names = 0x5104;          /* D_5104: Names[][14] */
    p.ds_Amount = 0x54F0;         /* D_54F0: Amount[] */
    p.ds_BaseTile = 0x6EF4;       /* D_6EF4: int16 far *BaseTile */
    p.ds_OrigShapeType = 0xB53E;  /* D_B53E: int16 far *OrigShapeType */
    p.ds_Equipment = 0xE658;      /* D_E658: Equipment[8] */
    p.ds_InvenOwner = 0xE64A;     /* D_E64A: InvenOwner */
    p.ds_WeightEquip = 0xE668;    /* D_E668: WeightEquip */
    p.ds_WeightInven = 0xE66A;    /* D_E66A: WeightInven */
    p.ds_AreaX = 0xBAFE;          /* D_BAFE: AreaX */
    p.ds_AreaY = 0xBB00;          /* D_BB00: AreaY */
    p.ds_Link = 0xC17C;           /* D_C17C: Link[] */
    p.ds_MapObjPtr = 0xD98C;      /* D_D98C: MapObjPtr[40][40] */
    p.ds_Time_M = 0x27EA;         /* gamestat.c Time_M */
    p.ds_Time_H = 0x27EB;         /* gamestat.c Time_H */
    p.ds_Date_D = 0x27EC;         /* gamestat.c Date_D */
    p.ds_Date_M = 0x27ED;         /* gamestat.c Date_M */
    p.ds_PartyListTop = 0;
    p.ds_TypeWeight = 0x763C;     /* status.c D_763C: far *TypeWeight */
    p.ds_StatusDirty = 0x0202;    /* gameloop.c StatusDirty */
    p.ds_TileFlag = 0x6DF0;       /* main.c D_6DF0: far *TileFlag */
    p.ds_TileFlag2 = 0x7640;      /* main.c D_7640: far *TileFlag2 */
    p.ds_NPCFlag = 0x4602;        /* BSS.ASM D_4602: far *NPCFlag */
    p.ds_VisibilityDirty = 0x0D45;/* npctrack.c VisibilityDirty */
    p.ds_NPCComMode = 0x53E4;     /* status.c D_53E4: far *NPCComMode */
    p.ds_NPCMode = 0x4706;        /* console.c D_4706: far *NPCMode */
    p.ds_FreeObjHead = 0xD98A;    /* object.c D_D98A: FreeObjHead */
    p.ds_FreeObjCount = 0xE626;   /* object.c D_E626: FreeObjCount */
    return p;
}

GameAdapterProfile MakeMdProfile() {
    GameAdapterProfile p;
    p.game_id = "md";
    p.profile_id = "md-gog-game";
    p.exe_sha256 = "c96758de1fb64ed223ca818762c82039d9420adca1a9d6a06a95ee9c515df8f3";
    p.has_vroomm = true;

    p.dgroup_delta = 0x2FAB;
    p.far_data_delta = 0x2BB4;
    p.con_delta = 0x2238;
    p.obj_delta = 0x1B09;
    p.stat_delta = 0x2077;
    p.stub_talkdr_delta = 0x2F88;

    p.off_CON_DrawCharCb = 0x02FF;
    p.off_CON_ScrollUpCb = 0x0371;
    p.off_CON_prompt = 0x1303;
    p.off_CON_EchoChar = 0x13D0;
    p.off_CON_gets = 0x2AF1;
    p.off_CON_putch0 = 0x2CAC;
    p.off_CON_putch = 0x3197;
    p.off_CON_printf = 0x33F8;

    p.off_GetObjectString = 0x4759;
    p.off_STAT_ShowParty = 0x009D;
    p.off_STAT_ShowPortrait = 0x03F1;
    p.off_STAT_ShowInventory = 0x11ED;
    p.off_TalkDriver = 0x0034; /* resident stub entry in stub_talkdr */

    p.ds_CurClip = 0x1BDB;
    p.ds_TextWindows = 0xEBD0;
    p.ds_IsInConversation = 0x2805;
    p.ds_TalkBuf = 0x6EC2;
    p.ds_VarInt = 0xEB86;
    p.ds_VarStr = 0xEBFA;
    p.ds_LinesBeforeMore = 0xEC42;
    p.ds_TalkNpcs = 0xECA4;
    p.ds_Talk_PC = 0xECDC;
    p.ds_InGetString = 0x1B8C;
    p.ds_MouseOn = 0x00DA;
    p.ds_Mouse = 0x3E66;
    p.ds_MouseMode = 0x1BAA;
    p.ds_StatusDisplay = 0x1BAC;
    p.ds_PendingCommand = 0x1BAE;
    p.ds_SelectMode = 0x1B84;
    p.ds_AllowMouseMov = 0x1BB0;
    p.ds_SoundFlag = 0x1687;
    p.ds_MusicAdapter = 0x00D6;
    p.ds_MapX = 0x167C;
    p.ds_MapY = 0x167E;
    p.ds_MapZ = 0x1680;
    p.ds_ObjStatus = 0x3266;
    p.ds_NPCStatus = 0x6CBA;
    p.ds_ObjPos = 0x78AE;
    p.ds_ObjShapeType = 0x9CC4;
    p.ds_InvenSlotObj = 0xEAD8;
    p.ds_InCombat = 0x16A4;
    p.ds_StatusMember = 0x1BA4;
    p.ds_Party = 0x4EA4;
    p.ds_PartySize = 0x9CC0;
    p.ds_Active = 0x167A;
    p.ds_SoloMember = 0x16A5;
    p.ds_ColorRed = 0x0810;
    p.ds_ColorText = 0x081E;
    p.ds_ColorPrompt = 0x081E;
    p.ds_TalkFlags = 0x6EC6;      /* TalkFlags[256] */
    p.ds_AvatarNotSolid = 0x1689; /* AvatarNotSolid (int16): 1 = walk through walls */
    p.ds_HitPoints = 0x6DBE;      /* HitPoints[256] */
    p.ds_STREN = 0x53B2;          /* STREN[256] */
    p.ds_DEXTE = 0x45D0;          /* DEXTE[256] */
    p.ds_INTEL = 0x760E;          /* INTEL[256] */
    p.ds_ExpPoints = 0x51AE;      /* uint16 ExpPoints[256] */
    p.ds_Talents = 0x16B0;        /* gamestat.c Talents[16] */
    p.ds_Level = 0x4EB6;          /* unsigned char far *Level */
    p.ds_GameFlags = 0x16AA;      /* int32 GameFlags: bit 0x10 = in dream */
    p.ds_Names = 0x50CE;          /* Names[][14] */
    p.ds_Amount = 0x54BA;         /* Amount[] */
    p.ds_BaseTile = 0x6EBE;       /* int16 far *BaseTile */
    p.ds_OrigShapeType = 0xB508;  /* int16 far *OrigShapeType */
    p.ds_Equipment = 0xEB04;      /* Equipment[8] */
    p.ds_InvenOwner = 0xEB18;     /* InvenOwner */
    p.ds_WeightEquip = 0xEB16;    /* WeightEquip */
    p.ds_WeightInven = 0xEB1A;    /* WeightInven */
    p.ds_AreaX = 0xC0FA;          /* AreaX */
    p.ds_AreaY = 0xC0FC;          /* AreaY */
    p.ds_Link = 0xC59C;           /* Link[] */
    p.ds_MapObjPtr = 0xDDB2;      /* MapObjPtr[40][40] */
    p.ds_TypeWeight = 0x7606;     /* main.c / BSS.ASM: far *TypeWeight */
    p.ds_StatusDirty = 0x0F12;    /* gameloop.c StatusDirty */
    p.ds_TileFlag = 0x6DBA;       /* main.c / BSS.ASM: far *TileFlag */
    p.ds_TileFlag2 = 0x760A;      /* main.c / BSS.ASM: far *TileFlag2 */
    p.ds_NPCFlag = 0x45CC;        /* BSS.ASM NPCFlag: far *NPCFlag */
    p.ds_VisibilityDirty = 0x1431;/* npctrack.c VisibilityDirty */
    p.ds_NPCComMode = 0x53AE;     /* BSS.ASM NPCComMode: far *NPCComMode */
    p.ds_NPCMode = 0x46D0;        /* BSS.ASM NPCMode: far *NPCMode */
    p.ds_Time_M = 0x1674;         /* gamestat.c Time_M */
    p.ds_Time_H = 0x1675;         /* gamestat.c Time_H */
    p.ds_Date_D = 0x1676;         /* gamestat.c Date_D */
    p.ds_Date_M = 0x1677;         /* gamestat.c Date_M */
    p.ds_PartyListTop = 0x1A8A;   /* status.c PartyListTop */
    p.ds_FreeObjHead = 0xDDB0;    /* object.c / BSS.ASM: FreeObjHead */
    p.ds_FreeObjCount = 0xEA4C;   /* object.c / BSS.ASM: FreeObjCount */
    return p;
}

/* ============================================================================
 * 3. Guest Memory Readers & Helpers
 * ============================================================================ */

std::string ReadGuestCString(uint16_t seg, uint16_t off, size_t max_len = 256) {
    std::string out;
    if (seg == 0 && off == 0) return out;
    PhysPt base = PhysMake(seg, off);
    out.reserve(std::min<size_t>(max_len, 64));
    for (size_t i = 0; i < max_len; ++i) {
        uint8_t b = mem_readb(base + PhysPt(i));
        if (b == 0) break;
        out.push_back(char(b));
    }
    return out;
}

bool CheckGuestBytes(uint16_t seg, uint16_t off, const uint8_t *sig, size_t len) {
    PhysPt base = PhysMake(seg, off);
    for (size_t i = 0; i < len; ++i) {
        if (mem_readb(base + PhysPt(i)) != sig[i]) return false;
    }
    return true;
}

bool HashDosFileSha256(const char *dos_name, std::string &out_hex) {
    uint16_t handle = 0;
    if (!DOS_OpenFile(dos_name, OPEN_READ, &handle)) {
        return false;
    }
    std::vector<uint8_t> all;
    all.reserve(350000);
    uint8_t buf[8192];
    for (;;) {
        uint16_t to_read = sizeof(buf);
        if (!DOS_ReadFile(handle, buf, &to_read)) break;
        if (to_read == 0) break;
        all.insert(all.end(), buf, buf + to_read);
        if (all.size() > 4 * 1024 * 1024) break; /* safety cap */
    }
    DOS_CloseFile(handle);
    if (all.empty()) return false;
    out_hex = Sha256Hex(all.data(), all.size());
    return true;
}

std::string GetEnvStr(const char *name) {
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

/* ============================================================================
 * 4. Runtime State
 * ============================================================================ */

struct RuntimeState {
    bool initialized = false;
    bool enabled = false;
    bool raw_capture = false;
    bool hud_labels_enabled = true;
    bool hover_tooltip_enabled = true;
    bool party_hud_enabled = true;
    bool combat_hud_enabled = true;
    bool quick_heal_enabled = true;
    bool gamepad_enabled = true;
    bool disable_ime_on_start = true;
    bool u7_mouse_enabled = true;
    bool u7_drag_enabled = true;
    bool u7_autowalk_enabled = true;
    bool u7_dblclick_enabled = true;
    /* Optional Cheats (all OFF by default) */
    bool cheat_debug_keys = false;
    bool cheat_debug_keys_explicit_off = false;
    bool cheat_god_mode = false;
    bool cheat_noclip = false;
    bool cheat_noclip_explicit_off = false;
    bool cheat_noclip_reset_done = false;
    std::string font_path;
    std::string pack_se_path;
    std::string pack_md_path;
    std::string log_path;
    std::ofstream log_file;

    FreeTypeFontCache font;
    FreeTypeFontCache title_font;
    TranslationPack pack;
    InputAliasTable aliases;
    LookLzcTable look_table;
    TalkNpcNameTable talk_names;
    GameAdapterProfile prof;

    /* Hover Tooltip state (Map objects/NPCs + Inventory/Equipment slots) */
    struct HoverTooltipState {
        int last_zone = 0;       /* 0=none, 1=map, 2=inven, 3=equip, 4=back */
        int last_key = -1;
        int64_t hover_since_ms = 0;
        int64_t last_visible_ms = 0;
        void Reset() { last_zone = 0; last_key = -1; hover_since_ms = 0; last_visible_ms = 0; }
    } hover_tip;

    /* Combat HUD state: Enemy floating HP bars & Floating Damage/Heal Popups */
    struct NpcCombatTrack {
        bool valid = false;
        uint8_t last_hp = 0;
        uint8_t peak_hp = 0;
        uint8_t ghost_hp = 0;
        int64_t ghost_start_ms = 0;
        int64_t last_hurt_ms = 0;
        uint16_t last_type = 0;
        uint8_t last_nst = 0;
        int16_t last_x = 0;
        int16_t last_y = 0;
        uint8_t last_z = 0;
        bool last_visible = false;
    };
    struct FloatingHpPopup {
        int16_t world_x = 0;
        int16_t world_y = 0;
        uint8_t world_z = 0;
        int16_t delta = 0;
        bool is_party = false;
        bool is_kill = false;
        std::string text;
        uint8_t r = 255, g = 88, b = 74;
        int64_t start_ms = 0;
        int duration_ms = 1350;
        int stagger_vpx = 0;
        int stagger_vpy = 0;
    };
    struct CombatHudState {
        NpcCombatTrack npc[256];
        std::vector<FloatingHpPopup> popups;
        int16_t last_map_x = -1;
        int16_t last_map_y = -1;
        int16_t last_map_z = -1;
        int64_t suppress_until_ms = 0;
        void Reset(int64_t suppress_ms = 0) {
            for (int i = 0; i < 256; ++i) npc[i] = NpcCombatTrack{};
            popups.clear();
            last_map_x = last_map_y = last_map_z = -1;
            suppress_until_ms = suppress_ms;
        }
    } combat_hud;

    /* Multi-Slot Save Manager metadata & host paths */
    struct SaveSlotMeta {
        int slot_id = 0; /* 0=live SAVEGAME, 1..6=manual slot_1..6, 7..8=auto_1..2 */
        bool exists = false;
        std::string title;
        std::string timestamp;
        std::string leader;
        int party_size = 0;
        int map_x = 0, map_y = 0, map_z = 0;
        std::string area_label;
        std::string game_time;
    };
    std::string save_dir_host;
    std::string slots_root_host;
    std::vector<SaveSlotMeta> cached_slots;
    std::string hud_toast_msg;
    int hud_toast_frames = 0;

    /* Adventure Journal & Persistent Conversation History */
    struct JournalLine {
        std::string time_tag;
        std::string text;
    };
    struct JournalNpc {
        int npc_id = 0;
        std::string name_zh;
        std::string last_time;
        std::vector<JournalLine> lines;
    };
    std::string journal_file_path;
    std::vector<JournalNpc> journal_npcs; /* most-recently spoken first */
    bool journal_dirty = false;

    /* Interactive P4 clickable red keywords & quick-keyword bar hotspots (in surface pixel coords) */
    struct ClickHotspot {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        std::string en_keyword;
        bool is_quick_bar = false;
        bool single_key_no_enter = false;
        int topic_page_delta = 0;
    };
    enum class TopicBarMode { Discovered = 0, AllNpc = 1, Off = 2 };
    struct DiscoveredTopic {
        std::string en_kw;
        std::string zh_label;
    };
    TopicBarMode topic_bar_mode = TopicBarMode::Discovered;
    std::string topics_file_path;
    std::vector<DiscoveredTopic> discovered_topics;
    std::unordered_map<std::string, size_t> discovered_index;
    std::unordered_set<std::string> conv_asked_stems;
    int topic_bar_page = 0;
    int topic_bar_total_pages = 1;
    uint16_t last_topic_scan_pc = 0xFFFF;
    int last_topic_scan_npc = -1;
    std::vector<std::vector<std::string>> cached_npc_key_blocks;
    bool cached_npc_has_name = false;
    bool cached_npc_has_job = false;
    bool cached_npc_has_bye = false;
    bool cached_npc_has_yes_no = false;
    std::vector<ClickHotspot> win2_hotspots;
    std::vector<ClickHotspot> win2_nav_items; /* Left-to-right keyboard-focusable bottom bar items */
    int win2_focus_idx = -1;
    uint16_t win2_focus_pc = 0xFFFF;
    int win2_focus_bar_kind = 0; /* 0=none, 1=unified, 2=getint, 3=getdigit, 4=askc, 5=pause */
    bool win2_focus_pin_bye = false;
    bool win2_waiting_pause = false;
    uint16_t win2_last_digit_prompt_pc = 0xFFFF;
    int win2_sb_x0 = 0, win2_sb_y0 = 0, win2_sb_x1 = 0, win2_sb_y1 = 0;
    int win2_sb_thumb_y0 = 0, win2_sb_thumb_y1 = 0;
    int win2_sb_max_scroll = 0;
    int win2_sb_avail_rows = 12;
    bool se_menu_visible = false;
    int se_menu_count = 0;
    int se_menu_sel = 0;
    int se_menu_target = -1;
    int se_menu_last_sent_sel = -1;
    int se_menu_step_cooldown = 0;
    int se_menu_steps_left = 0;
    int se_menu_x0 = 0, se_menu_x1 = 0;
    int se_menu_ry0[4] = {0, 0, 0, 0};
    int se_menu_ry1[4] = {0, 0, 0, 0};
    int mouse_surf_x = -1;
    int mouse_surf_y = -1;
    int last_out_w = 640;
    int last_out_h = 400;

    /* Ultima VII-style mouse state machine (0-byte guest modification) */
    enum class U7Zone { None = 0, Map = 1, EquipInvenSlot = 2, RightPanel = 3 };
    enum class U7ActStage {
        Idle = 0,
        SwitchToMember,
        WaitSwitchMember,
        WaitInvenSlot,
        AutoWalk,
        ClickDropIconMove,
        ClickDropIconDown,
        ClickDropIconUp,
        SendHotkey,
        Click1Move,
        Click1Down,
        Click1Up,
        WaitBeforeClick2,
        Click2Move,
        Click2Down,
        Click2Up,
        RestorePartyMode,
        RestoreCursor
    };
    struct U7Action {
        U7ActStage stage = U7ActStage::Idle;
        uint16_t hotkey = 0; /* 0 = no hotkey (native click) */
        bool use_drop_icon = false; /* Click HUD Drop icon instead of 'd' so StatusMember is preserved */
        int switch_member = -1;     /* >= 0: temporarily switch Solo Mode to party index for Get */
        int prev_solo_member = -1;  /* Original SoloMember (-1 = Party Mode) to restore afterward */
        bool restore_party_after = false;
        int x0 = 0, y0 = 0;
        bool has_pos2 = false;
        int x1 = 0, y1 = 0;
        bool track_world = false;
        int target_wx = 0, target_wy = 0, target_wz = 0;
        int desired_reach = 1;
        bool has_push_dir = false;
        int push_dx = 0, push_dy = 0;
        int last_map_x = -1, last_map_y = -1;
        int stuck_frames = 0;
        bool walk_holding = false;
        int wait_frames = 0;
        int timeout_frames = 0;
        bool saw_in_gets = false;
        int16_t open_container_on_arrive = -1; /* >= 0: open 2-pane Container Modal upon AutoWalk arrival */
        int inven_action_member = -1;          /* >= 0: WaitInvenSlot target party member index */
        int16_t inven_action_obj = -1;         /* Target object handle in InvenSlotObj[] or Equipment[] */
        bool inven_action_is_equip = false;    /* true = Equipment[0..7], false = InvenSlotObj[0..15] */
        int inven_action_cmd = 0;              /* 3=Use, 6=Look, 8=Equip/Unequip, 9=Drop */
        int16_t equip_feedback_obj = -1;       /* >= 0x100: show in-modal Equip/Unequip toast after click */
        bool equip_feedback_was_eq = false;
    };
    struct U7MouseState {
        bool rmb_moving = false;
        bool rmb_cancel_swallow = false;
        bool lmb_down = false;
        bool lmb_dragging = false;
        bool lmb_swallow_up = false;
        int drag_start_vx = 0, drag_start_vy = 0;
        int drag_cur_vx = 0, drag_cur_vy = 0;
        U7Zone drag_start_zone = U7Zone::None;
        bool pending_click_active = false;
        int pending_click_vx = 0, pending_click_vy = 0;
        U7Zone pending_click_zone = U7Zone::None;
        int64_t pending_click_ms = 0;
        int cur_vx = 160, cur_vy = 100;
        U7Action act;

        void Reset() {
            rmb_moving = rmb_cancel_swallow = false;
            lmb_down = lmb_dragging = lmb_swallow_up = false;
            pending_click_active = false;
            drag_start_zone = pending_click_zone = U7Zone::None;
            act = U7Action{};
        }
    } u7;

    /* Integrated In-Game Esc Menu & Controls Guide (0-byte guest modification) */
    enum class EscMenuPage {
        None = 0,
        Main = 1,
        Controls = 2,
        Settings = 3,
        ConfirmSave = 4,
        ConfirmLoad = 5,
        ConfirmQuit = 6,
        SaveSlots = 7,
        LoadSlots = 8,
        Journal = 9,
        Automap = 10
    };
    enum class EscCmdStage {
        Idle = 0,
        SendSaveKey,
        WaitSavePrompt,
        WaitSaveDone,
        SendLoadKey,
        WaitLoadPrompt,
        SendQuitKey,
        WaitQuitPrompt
    };
    struct EscHitbox {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        int action_id = 0;
    };
    struct EscMenuState {
        EscMenuPage page = EscMenuPage::None;
        int sel_idx = 0;
        int controls_tab = 0;
        int journal_tab = 0;         /* 0=dialogue, 1=clues, 2=overview */
        int journal_npc_sel = 0;
        int journal_npc_scroll = 0;
        int journal_line_scroll = 0;
        int journal_topic_scroll = 0;
        int map_view_z = 0;          /* currently viewed map level (0..5) */
        int map_center_x = 0;        /* center tile X of automap viewport */
        int map_center_y = 0;        /* center tile Y of automap viewport */
        int map_zoom = 2;            /* 1 = wide, 2 = regional (default), 4 = close */
        bool map_reveal_all = false; /* false = fog of war, true = full world preview */
        bool map_dragging = false;
        int map_drag_start_sx = 0;
        int map_drag_start_sy = 0;
        int map_drag_start_cx = 0;
        int map_drag_start_cy = 0;
        int map_vp_x0 = 0, map_vp_y0 = 0, map_vp_w = 0, map_vp_h = 0;
        int slot_sel = 0;            /* selected slot index in SaveSlots / LoadSlots */
        int confirm_slot_id = -1;    /* slot_id being confirmed in ConfirmSave / ConfirmLoad */
        int pending_save_slot = -1;  /* slot_id to mirror SAVEGAME to after WaitSaveDone */
        std::string toast_msg;
        int toast_frames = 0;
        bool swallow_mouse_up = false;
        EscCmdStage cmd_stage = EscCmdStage::Idle;
        bool cmd_quit_after_save = false;
        int cmd_wait_frames = 0;
        int cmd_timeout_frames = 0;
        std::vector<EscHitbox> hitboxes;

        bool IsOpen() const { return page != EscMenuPage::None; }
        void Reset() {
            page = EscMenuPage::None;
            sel_idx = 0;
            controls_tab = 0;
            journal_tab = 0;
            journal_npc_sel = 0;
            journal_npc_scroll = 0;
            journal_line_scroll = 0;
            journal_topic_scroll = 0;
            map_view_z = 0;
            map_center_x = 0;
            map_center_y = 0;
            map_zoom = 2;
            map_reveal_all = false;
            map_dragging = false;
            map_vp_x0 = map_vp_y0 = map_vp_w = map_vp_h = 0;
            slot_sel = 0;
            confirm_slot_id = -1;
            pending_save_slot = -1;
            toast_msg.clear();
            toast_frames = 0;
            swallow_mouse_up = false;
            cmd_stage = EscCmdStage::Idle;
            cmd_quit_after_save = false;
            cmd_wait_frames = 0;
            cmd_timeout_frames = 0;
            hitboxes.clear();
        }
    } esc_menu;

    /* Floating Object/NPC Context Menu & 2-Pane Container Loot/Stash Modal */
    bool context_menu_enabled = true;
    struct ContextMenuItem {
        std::string label;
        std::string key_hint;
        int cmd_id = 0;
        bool primary = false;
        bool danger = false;
    };
    struct ContextMenuState {
        bool open = false;
        int anchor_sx = 0, anchor_sy = 0;
        int target_vx = 0, target_vy = 0;
        int16_t target_obj = -1;
        int target_wx = 0, target_wy = 0, target_wz = 0;
        bool is_map_target = false;
        bool is_equip_slot = false;
        std::string title;
        std::vector<ContextMenuItem> items;
        std::vector<EscHitbox> hitboxes;
        int sel_idx = 0;
        int box_x0 = 0, box_y0 = 0, box_x1 = 0, box_y1 = 0;
        void Close() {
            open = false;
            target_obj = -1;
            items.clear();
            hitboxes.clear();
            sel_idx = 0;
        }
    } ctx_menu;

    struct ContainerModalState {
        bool open = false;
        int16_t container_obj = -1;
        bool is_map_container = true;
        int cont_wx = 0, cont_wy = 0, cont_wz = 0;
        int recipient_member = 0;
        int left_scroll = 0;
        int right_scroll = 0;
        bool focus_right = false;
        int left_sel = 0;
        int right_sel = 0;
        bool take_all_active = false;
        int take_all_cooldown = 0;
        bool dirty = false;
        std::string toast_msg;
        int toast_frames = 0;
        std::vector<EscHitbox> hitboxes;
        int panel_x0 = 0, panel_y0 = 0, panel_x1 = 0, panel_y1 = 0;
        void Close() {
            open = false;
            container_obj = -1;
            focus_right = false;
            left_sel = 0;
            right_sel = 0;
            take_all_active = false;
            take_all_cooldown = 0;
            dirty = false;
            toast_msg.clear();
            toast_frames = 0;
            hitboxes.clear();
        }
    } cont_modal;

    struct PartyTradeModalState {
        bool open = false;
        int left_member = 0;
        int right_member = 1;
        int left_scroll = 0;
        int right_scroll = 0;
        bool focus_right = false;
        int left_sel = 0;
        int right_sel = 0;
        bool equip_view = false;          /* true: Right pane shows Left member's equipped gear (supports solo!) */
        std::vector<int16_t> left_stack;  /* Opened nested container chain on Left pane */
        std::vector<int16_t> right_stack; /* Opened nested container chain on Right pane */
        int last_row_action = 0;          /* For double-click container open detection */
        int64_t last_row_click_ms = 0;
        bool dirty = false;
        std::string toast_msg;
        int toast_frames = 0;
        std::vector<EscHitbox> hitboxes;
        int panel_x0 = 0, panel_y0 = 0, panel_x1 = 0, panel_y1 = 0;
        void Close() {
            open = false;
            left_scroll = 0;
            right_scroll = 0;
            focus_right = false;
            left_sel = 0;
            right_sel = 0;
            equip_view = false;
            left_stack.clear();
            right_stack.clear();
            last_row_action = 0;
            last_row_click_ms = 0;
            dirty = false;
            toast_msg.clear();
            toast_frames = 0;
            hitboxes.clear();
        }
    } trade_modal;

    struct PartyStatusModalState {
        bool open = false;
        int sel_member = 0;
        bool dirty = false;
        std::string toast_msg;
        int toast_frames = 0;
        std::vector<EscHitbox> hitboxes;
        int panel_x0 = 0, panel_y0 = 0, panel_x1 = 0, panel_y1 = 0;
        void Close() {
            open = false;
            dirty = false;
            toast_msg.clear();
            toast_frames = 0;
            hitboxes.clear();
        }
    } party_modal;

    /* Ranged aiming reticle & target lock-on tracking (SelectMode == 1) */
    uint8_t prev_select_mode = 0;
    uint32_t aim_pulse_tick = 0;

    /* Native Windows XInput Gamepad + Right-Stick Virtual Cursor state */
    struct GamepadState {
        bool connected = false;
        bool mode_active = false;   /* True after gamepad input; auto-hides on real kbd/mouse */
        bool in_dispatch = false;   /* Re-entrancy guard during synthetic dispatch */
        uint16_t prev_buttons = 0;
        bool prev_lt = false;
        bool prev_rt = false;
        int prev_dir8 = -1;
        int prev_nav_dir = -1;
        int64_t dir_repeat_ms = 0;
        int64_t nav_repeat_ms = 0;
        int64_t rscroll_ms = 0;
        int64_t last_poll_ms = 0;
        double vcur_fx = 320.0;
        double vcur_fy = 200.0;
        int vcur_vis_frames = 0;
        int active_slot = -1;
    } gamepad;

    uint16_t active_psp = 0;
    uint16_t load_seg = 0;
    uint16_t dgroup_seg = 0;
    uint16_t con_seg = 0;
    uint16_t obj_seg = 0;
    uint16_t stat_seg = 0;
    uint16_t talkdr_seg = 0;
    uint16_t stub_talkdr_seg = 0;

    /* Launcher profile state (SAVAGE.EXE / MARTIAN.EXE, R10 profile switching) */
    struct LauncherCaption {
        int x0 = 0, y0 = 0, x1 = 320, y1 = 200; /* 320x200 virtual coords */
        uint8_t fg_pal = 15;
        uint8_t bg_pal = 0;
        bool fill_bg = false;
        bool center = false;
        std::string raw_zh;
        std::vector<StyledLine> lines;
    };
    struct LauncherClickBtn {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        uint16_t bios_key = 0;
    };
    bool is_launcher = false;
    uint16_t launcher_main_seg = 0;
    uint16_t launcher_txtputs_seg = 0;
    uint16_t launcher_txtprintf_seg = 0;
    uint16_t launcher_off_reset = 0;
    uint16_t launcher_off_fade = 0;
    uint16_t launcher_off_print = 0;
    uint16_t launcher_off_loadlzc = 0;
    uint16_t launcher_off_txtputs = 0;
    uint16_t launcher_off_txtprintf1 = 0;
    uint16_t launcher_off_txtprintf2 = 0;
    bool launcher_suppress_puts = false;
    uint16_t launcher_ret_cs = 0;
    uint16_t launcher_ret_ip = 0;
    int md_credit_card = -1;
    bool md_credit_shown = false;
    bool md_menu_active = false;
    std::string launcher_player_name;
    std::vector<LauncherCaption> launcher_captions;
    std::vector<LauncherClickBtn> launcher_click_btns;
    bool launcher_click_anywhere_continue = false;

    /* MD VROOMM tracking */
    uint16_t last_vroomm_talkdr_seg = 0;
    uint16_t last_vroomm_talkdr_gen = 0;
    uint32_t vroomm_reload_events = 0;

    /* Logical layout width in 2x pixels (288 for win2, 256 for win3).
     * We layout in 2x reference coordinates and scale identically or re-layout at current render scale. */
    int current_scale = 2; /* 2 -> 640x400 (14px font), 4 -> 1280x800 (28px font) */

    WindowOverlay win[4];

    /* Active CON_printf tracking */
    bool in_con_printf = false;
    uint16_t printf_ret_cs = 0;
    uint16_t printf_ret_ip = 0;
    int printf_win = -1;
    bool suppress_printf = false;

    /* Active script text run tracking (Window 2 Talk) */
    uint16_t active_run_start = 0xFFFF;
    uint16_t active_run_end = 0xFFFF;
    bool active_run_committed = false;
    bool suppress_win2_script = false;
    int zh_lines_since_pause = 0;
    std::string win2_pending_prefix; /* Combines CON_printf("You see ") inline with NPC description */
    std::string win2_active_speaker; /* Current portrait nameplate speaker in Window 2 conversation */
    std::string win2_pending_speaker_tag; /* Emitted as 【角色名】 before next interjection line */
    std::string win2_book_para;      /* Reflows wrapped MDTEXT.LZC book lines into clean CJK paragraphs */

    /* Look combiner (Window 3 Message Log) */
    bool look_pending = false;
    std::string look_buf;
    int last_obj_num = -1;
    bool last_obj_valid = false;
    bool win3_last_ended_nl = true;

    /* High-Res Automap & Fog of War (MAP + CHUNKS + MAPTILES.VGA) */
    AutomapWorld automap_world;
    AutomapFogOfWar automap_fow;
    bool automap_fow_dirty = false;
    std::string automap_fow_path;
    int automap_last_x = -1;
    int automap_last_y = -1;
    int automap_last_z = -1;
    int automap_save_cooldown = 0;
    uint32_t automap_frame_tick = 0;

    /* Stats */
    uint32_t stat_dlg_hits = 0;
    uint32_t stat_dlg_misses = 0;
    uint32_t stat_ui_hits = 0;
    uint32_t stat_obj_hits = 0;
    uint32_t stat_draw_suppressed = 0;

    void Log(const std::string &msg) {
        LOG_MSG("[WOU_ZH] %s", msg.c_str());
        if (log_file.is_open()) {
            log_file << msg << "\n";
            log_file.flush();
        }
    }

    void ResetSession() {
        g_wou_zh_hooks_active = false;
        active_psp = 0;
        load_seg = dgroup_seg = con_seg = obj_seg = stat_seg = talkdr_seg = stub_talkdr_seg = 0;
        is_launcher = false;
        launcher_main_seg = launcher_txtputs_seg = launcher_txtprintf_seg = 0;
        launcher_off_reset = launcher_off_fade = launcher_off_print = launcher_off_loadlzc = launcher_off_txtputs = 0;
        launcher_off_txtprintf1 = launcher_off_txtprintf2 = 0;
        launcher_suppress_puts = false;
        launcher_ret_cs = launcher_ret_ip = 0;
        md_credit_card = -1;
        md_credit_shown = false;
        md_menu_active = false;
        launcher_player_name.clear();
        launcher_captions.clear();
        launcher_click_btns.clear();
        launcher_click_anywhere_continue = false;
        se_menu_visible = false;
        se_menu_count = 0;
        se_menu_sel = 0;
        se_menu_target = -1;
        se_menu_last_sent_sel = -1;
        se_menu_step_cooldown = 0;
        se_menu_steps_left = 0;
        last_vroomm_talkdr_seg = 0;
        last_vroomm_talkdr_gen = 0;
        vroomm_reload_events = 0;
        in_con_printf = false;
        printf_ret_cs = printf_ret_ip = 0;
        printf_win = -1;
        suppress_printf = false;
        active_run_start = active_run_end = 0xFFFF;
        active_run_committed = false;
        suppress_win2_script = false;
        zh_lines_since_pause = 0;
        win2_waiting_pause = false;
        win2_last_digit_prompt_pc = 0xFFFF;
        win2_pending_prefix.clear();
        win2_active_speaker.clear();
        win2_pending_speaker_tag.clear();
        win2_book_para.clear();
        look_pending = false;
        look_buf.clear();
        last_obj_num = -1;
        last_obj_valid = false;
        win3_last_ended_nl = true;
        for (int i = 0; i < 4; ++i) win[i].Clear();
        win[2].max_history_lines = 512;
        win2_sb_x0 = win2_sb_y0 = win2_sb_x1 = win2_sb_y1 = 0;
        win2_sb_max_scroll = 0;
        win2_hotspots.clear();
        win2_nav_items.clear();
        win2_focus_idx = -1;
        win2_focus_pc = 0xFFFF;
        win2_focus_bar_kind = 0;
        win2_focus_pin_bye = false;
        prev_select_mode = 0;
        aim_pulse_tick = 0;
        gamepad.prev_buttons = 0;
        gamepad.prev_lt = false;
        gamepad.prev_rt = false;
        gamepad.prev_dir8 = -1;
        gamepad.prev_nav_dir = -1;
        gamepad.vcur_vis_frames = 0;
        gamepad.in_dispatch = false;
        party_modal.Close();
        conv_asked_stems.clear();
        topic_bar_page = 0;
        topic_bar_total_pages = 1;
        last_topic_scan_pc = 0xFFFF;
        last_topic_scan_npc = -1;
        cached_npc_key_blocks.clear();
        cached_npc_has_name = false;
        cached_npc_has_job = false;
        cached_npc_has_bye = false;
        cached_npc_has_yes_no = false;
        if (u7.rmb_moving || u7.act.walk_holding) {
            Mouse_ButtonReleased(0);
        }
        u7.Reset();
        esc_menu.Reset();
        ctx_menu.Close();
        cont_modal.Close();
        trade_modal.Close();
        hover_tip.Reset();
        combat_hud.Reset(0);
        hud_toast_msg.clear();
        hud_toast_frames = 0;
        cached_slots.clear();
        save_dir_host.clear();
        slots_root_host.clear();
        journal_file_path.clear();
        journal_npcs.clear();
        journal_dirty = false;
        automap_world.Clear();
        automap_fow.Clear();
        automap_fow_dirty = false;
        automap_fow_path.clear();
        automap_last_x = automap_last_y = automap_last_z = -1;
        automap_save_cooldown = 0;
        automap_frame_tick = 0;
        pack.Clear();
        aliases.Clear();
        look_table.Clear();
        talk_names.Clear();
    }
};

RuntimeState g_rt;

/* Helper: read current TextWindow index (0..3) and clip struct from DGROUP */
struct ClipSnapshot {
    int win_idx = -1;
    uint8_t ox = 0, oy = 0, cols = 0, rows = 0;
    uint8_t cx = 0, cy = 0, fg = 0, bg = 0, attr = 0;
};

ClipSnapshot ReadCurrentClip() {
    ClipSnapshot s;
    uint16_t cur_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_CurClip));
    if (cur_off >= g_rt.prof.ds_TextWindows && cur_off < g_rt.prof.ds_TextWindows + 36) {
        s.win_idx = int((cur_off - g_rt.prof.ds_TextWindows) / 9);
    }
    PhysPt p = PhysMake(g_rt.dgroup_seg, cur_off);
    s.ox = mem_readb(p + 0);
    s.oy = mem_readb(p + 1);
    s.cols = mem_readb(p + 2);
    s.rows = mem_readb(p + 3);
    s.cx = mem_readb(p + 4);
    s.cy = mem_readb(p + 5);
    s.fg = mem_readb(p + 6);
    s.bg = mem_readb(p + 7);
    s.attr = mem_readb(p + 8);
    return s;
}

TokenContext ReadLiveTokenContext() {
    TokenContext ctx;
    auto read_var_str = [&](int idx) -> std::string {
        uint16_t ptr_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_VarStr + uint16_t(idx * 2)));
        if (ptr_off == 0) return "";
        return ReadGuestCString(g_rt.dgroup_seg, ptr_off, 48);
    };
    ctx.var_P = read_var_str(25); /* 'P' - 0x37 */
    ctx.var_N = read_var_str(23); /* 'N' - 0x37 */
    if (!ctx.var_N.empty()) {
        std::string zh_n;
        if (g_rt.pack.LookupUi(1, ctx.var_N, zh_n)) ctx.var_N = zh_n;
    }
    ctx.var_G = read_var_str(16); /* 'G' - 0x37 */
    if (g_rt.prof.game_id == "md") {
        if (ctx.var_G == "Sir" || ctx.var_G == "sir") ctx.var_G = "先生";
        else if (ctx.var_G == "Madam" || ctx.var_G == "madam" || ctx.var_G == "Ma'am") ctx.var_G = "女士";
    }
    ctx.var_Y = read_var_str(34); /* 'Y' - 0x37 */
    if (!ctx.var_Y.empty()) {
        std::string zh_y;
        if (g_rt.pack.LookupUi(1, ctx.var_Y, zh_y)) ctx.var_Y = zh_y;
    }
    ctx.var_Z = read_var_str(35); /* 'Z' - 0x37 */
    for (int i = 0; i < 10; ++i) {
        ctx.var_int[i] = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_VarInt + uint16_t(i * 2))));
    }
    return ctx;
}

/* ---- Discovered Topics Notebook & Live TalkBuf OP_KEY Topic Matcher ---- */

bool IsBasicOrHiddenTopic(const std::string &w) {
    if (w.size() < 2) return true;
    bool all_digit = true;
    for (unsigned char c : w) {
        if (c < '0' || c > '9') { all_digit = false; break; }
    }
    if (all_digit) return true;
    static const char *kSkip[] = {
        "name", "job", "bye", "yes", "no", "look", "cheat", "other",
        "none", "noth", "exit", "quit"
    };
    for (const char *s : kSkip) {
        if (w == s) return true;
    }
    return false;
}

std::string NormalizeTopicEnToken(const std::string &raw) {
    std::string out;
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '\'') {
            out.push_back(char(std::tolower(c)));
        } else if (!out.empty()) {
            break; /* first token only (matches talkdr.c single-word keyword matching) */
        }
    }
    return out;
}

std::string ExtractZhOnlyFromKwLabel(const std::string &label_utf8) {
    std::string s = label_utf8;
    size_t lp = s.rfind('(');
    if (lp != std::string::npos && lp > 0) {
        s = s.substr(0, lp);
    }
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    return s;
}

bool HasNonAsciiBytes(const std::string &s) {
    for (unsigned char c : s) {
        if (c >= 0x80u) return true;
    }
    return false;
}

std::string ResolveTopicsFilePath() {
    if (!g_rt.topics_file_path.empty()) return g_rt.topics_file_path;
    std::string env_p = GetEnvStr("WOU_ZH_TOPICS_FILE");
    if (!env_p.empty()) {
        g_rt.topics_file_path = env_p;
        return env_p;
    }
    if (!g_rt.log_path.empty()) {
        size_t slash = g_rt.log_path.find_last_of("/\\");
        std::string dir = (slash != std::string::npos) ? g_rt.log_path.substr(0, slash + 1) : std::string();
        g_rt.topics_file_path = dir + "discovered_topics_" + g_rt.prof.game_id + ".txt";
        return g_rt.topics_file_path;
    }
    return {};
}

void SaveDiscoveredTopics() {
    std::string path = ResolveTopicsFilePath();
    if (path.empty()) return;
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out) return;
    out << "# WOU_ZH_DISCOVERED_TOPICS v1\n";
    for (const auto &dt : g_rt.discovered_topics) {
        out << dt.en_kw << "\t" << dt.zh_label << "\n";
    }
}

void LoadDiscoveredTopics() {
    g_rt.discovered_topics.clear();
    g_rt.discovered_index.clear();
    std::string path = ResolveTopicsFilePath();
    if (path.empty()) return;
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string en = NormalizeTopicEnToken(line.substr(0, tab));
        std::string zh = line.substr(tab + 1);
        if (en.empty() || IsBasicOrHiddenTopic(en) || zh.empty()) continue;
        if (g_rt.discovered_index.find(en) == g_rt.discovered_index.end()) {
            g_rt.discovered_index[en] = g_rt.discovered_topics.size();
            g_rt.discovered_topics.push_back({en, zh});
        }
    }
    if (!g_rt.discovered_topics.empty()) {
        g_rt.Log("Loaded discovered topics (" + std::to_string(g_rt.discovered_topics.size()) + "): " + path);
    }
}

void RecordDiscoveredTopic(const std::string &en_raw, const std::string &zh_raw) {
    if (g_rt.is_launcher) return;
    std::string en = NormalizeTopicEnToken(en_raw);
    if (en.empty() || IsBasicOrHiddenTopic(en)) return;

    std::string zh = ExtractZhOnlyFromKwLabel(zh_raw);
    if (zh.empty() || !HasNonAsciiBytes(zh)) {
        std::string mapped;
        if (g_rt.aliases.LookupDisplayZh(en, mapped)) {
            zh = mapped;
        }
    }
    if (zh.empty()) {
        zh = en;
        if (!zh.empty() && zh[0] >= 'a' && zh[0] <= 'z') zh[0] = char(zh[0] - 'a' + 'A');
    }
    /* Keep pill label compact (<= 6 CJK chars / 18 bytes) */
    if (zh.size() > 24 && HasNonAsciiBytes(zh)) {
        std::string mapped;
        if (g_rt.aliases.LookupDisplayZh(en, mapped) && mapped.size() <= 24) zh = mapped;
    }

    auto it = g_rt.discovered_index.find(en);
    if (it != g_rt.discovered_index.end()) {
        auto &existing = g_rt.discovered_topics[it->second];
        if (!HasNonAsciiBytes(existing.zh_label) && HasNonAsciiBytes(zh)) {
            existing.zh_label = zh;
            SaveDiscoveredTopics();
        }
        return;
    }
    g_rt.discovered_index[en] = g_rt.discovered_topics.size();
    g_rt.discovered_topics.push_back({en, zh});
    SaveDiscoveredTopics();
}

/* ---- Shared Guest Helpers: MaxHP, Clock, Area, LOOK.LZC & Host Multi-Slot FS ---- */

uint8_t ComputeNpcMaxHp(uint8_t npc) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_STREN == 0 || g_rt.prof.ds_Level == 0) return 30;
    const bool is_md = (g_rt.prof.game_id == "md");
    if (is_md && npc == 6) return 240;
    uint8_t eff_npc = (is_md && npc == 0) ? 1 : npc;
    uint16_t lvl_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Level));
    uint16_t lvl_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Level + 2)));
    int str_val = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + eff_npc))));
    int lvl_val = (lvl_seg != 0) ? int(mem_readb(PhysMake(lvl_seg, uint16_t(lvl_off + eff_npc)))) : 1;
    int hp = is_md ? (str_val * 2 + lvl_val * 24) : (str_val * 2 + lvl_val * 4);
    if (hp < 1) hp = 1;
    if (hp > 255) hp = 255;
    return uint8_t(hp);
}

/* Verified MonsterHP tables from SE monsdata.c (47 classes) & MD MONSDATA.ASM (49 classes). */
uint8_t LookupMonsterBaseHp(bool is_md, uint16_t obj_type) {
    struct MonHpEntry { uint16_t type; uint8_t hp; };
    if (is_md) {
        static const MonHpEntry kMdMonHp[] = {
            {0x157, 90}, {0x158, 90}, {0x156, 60}, {0x159, 30}, {0x15A, 60}, {0x15B, 60},
            {0x15C, 90}, {0x15D, 90}, {0x15E, 90}, {0x15F, 90}, {0x160, 90}, {0x161, 90},
            {0x162, 90}, {0x163, 90}, {0x164, 90}, {0x165, 90}, {0x166, 40}, {0x171, 30},
            {0x167, 45}, {0x168, 35}, {0x169, 20}, {0x174, 40}, {0x179, 80}, {0x17A, 10},
            {0x17C, 30}, {0x175, 100}, {0x16A, 10}, {0x17F, 30}, {0x16B, 20}, {0x16C, 20},
            {0x091, 20}, {0x180, 25}, {0x181, 10}, {0x16D, 20}, {0x176, 20}, {0x178, 30},
            {0x17B, 30}, {0x17D, 255}, {0x182, 40}, {0x177, 20}, {0x16E, 30}, {0x16F, 30},
            {0x183, 20}, {0x170, 20}, {0x18E, 90}, {0x187, 255}, {0x198, 90}, {0x1A8, 90},
            {0x193, 255}
        };
        for (const auto &e : kMdMonHp) {
            if (e.type == obj_type) return e.hp;
        }
        return 0;
    } else {
        static const MonHpEntry kSeMonHp[] = {
            {0x136, 10}, {0x137, 10}, {0x138, 10}, {0x139, 10}, {0x13A, 10}, {0x13B, 10},
            {0x13C, 10}, {0x13E, 10}, {0x13F, 10}, {0x140, 10}, {0x141, 10}, {0x142, 10},
            {0x143, 10}, {0x144, 10}, {0x145, 15}, {0x146, 10}, {0x13D, 3},  {0x126, 255},
            {0x128, 40}, {0x11C, 20}, {0x121, 50}, {0x129, 60}, {0x12F, 25}, {0x131, 50},
            {0x120, 10}, {0x11B, 20}, {0x12C, 20}, {0x147, 25}, {0x14A, 20}, {0x14B, 35},
            {0x14C, 20}, {0x14D, 25}, {0x14E, 20}, {0x14F, 40}, {0x123, 30}, {0x12B, 3},
            {0x12D, 30}, {0x12E, 25}, {0x133, 25}, {0x134, 5},  {0x135, 8},  {0x150, 10},
            {0x151, 7},  {0x148, 20}, {0x149, 10}, {0x11A, 10}, {0x124, 10}
        };
        for (const auto &e : kSeMonHp) {
            if (e.type == obj_type) return e.hp;
        }
        return 0;
    }
}

uint8_t ComputeNpcDisplayMaxHp(uint8_t npc, bool is_party, uint16_t obj_type) {
    const bool is_md = (g_rt.prof.game_id == "md");
    if (is_party || (is_md && npc == 6)) return ComputeNpcMaxHp(npc);
    uint8_t mon_hp = LookupMonsterBaseHp(is_md, obj_type);
    if (mon_hp > 0) return mon_hp;
    return ComputeNpcMaxHp(npc);
}

std::string ReadPartyMemberNameZh(int party_idx) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_Names == 0 || party_idx < 0 || party_idx >= 16) return {};
    std::string raw = ReadGuestCString(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Names + party_idx * 14), 14);
    if (raw.empty()) return {};
    std::string zh;
    if (g_rt.pack.LookupUi(1, raw, zh) || g_rt.pack.LookupObject(-1, raw, zh)) return zh;
    return raw;
}

std::string FormatGameClockZh(bool with_date = true) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_Time_H == 0) return {};
    int h = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Time_H)));
    int m = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Time_M)));
    int d = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Date_D)));
    int mo = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Date_M)));
    char buf[64];
    if (with_date && mo > 0 && d > 0) {
        snprintf(buf, sizeof(buf), "%d月%d日 %02d:%02d", mo, d, h % 24, m % 60);
    } else {
        snprintf(buf, sizeof(buf), "%02d:%02d", h % 24, m % 60);
    }
    return buf;
}

std::string FormatCurrentAreaLabelZh() {
    if (g_rt.dgroup_seg == 0) return {};
    int wz = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)))) & 0x0F;
    if (g_rt.prof.game_id == "md") {
        if (g_rt.prof.ds_GameFlags != 0 &&
            (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u)) {
            return "夢境世界";
        }
        if (wz == 0) return "火星地表";
        char buf[32];
        snprintf(buf, sizeof(buf), "火星地下 %d 層", wz);
        return buf;
    } else {
        if (wz == 0) return "伊歐登地表";
        char buf[32];
        snprintf(buf, sizeof(buf), "地下洞窟 %d 層", wz);
        return buf;
    }
}

bool LoadLookLzcFromDos() {
    g_rt.look_table.Clear();
    uint16_t handle = 0;
    if (!DOS_OpenFile("LOOK.LZC", OPEN_READ, &handle)) {
        if (!DOS_OpenFile("look.lzc", OPEN_READ, &handle)) return false;
    }
    std::vector<uint8_t> raw;
    raw.reserve(32768);
    uint8_t buf[4096];
    for (;;) {
        uint16_t n = sizeof(buf);
        if (!DOS_ReadFile(handle, buf, &n) || n == 0) break;
        raw.insert(raw.end(), buf, buf + n);
        if (raw.size() > 512 * 1024) break;
    }
    DOS_CloseFile(handle);
    if (raw.empty()) return false;
    if (g_rt.look_table.LoadFromLzcBuffer(raw.data(), raw.size())) {
        g_rt.Log("Loaded LOOK.LZC tile table (" + std::to_string(g_rt.look_table.Size()) + " entries)");
        return true;
    }
    return false;
}

bool LoadTalkNamesFromDos() {
    g_rt.talk_names.Clear();
    uint16_t handle = 0;
    if (!DOS_OpenFile("TALK.LZC", OPEN_READ, &handle)) {
        if (!DOS_OpenFile("talk.lzc", OPEN_READ, &handle)) return false;
    }
    std::vector<uint8_t> raw;
    raw.reserve(256 * 1024);
    uint8_t buf[8192];
    for (;;) {
        uint16_t n = sizeof(buf);
        if (!DOS_ReadFile(handle, buf, &n) || n == 0) break;
        raw.insert(raw.end(), buf, buf + n);
        if (raw.size() > 2 * 1024 * 1024) break;
    }
    DOS_CloseFile(handle);
    if (raw.empty()) return false;
    if (g_rt.talk_names.LoadFromTalkLzcBuffer(raw.data(), raw.size())) {
        g_rt.Log("Loaded TALK.LZC NPC name table (" + std::to_string(g_rt.talk_names.Size()) + " NPCs)");
        return true;
    }
    return false;
}

bool ReadDosWholeFile(const char *upper_name, const char *lower_name,
                      std::vector<uint8_t> &out, size_t max_bytes) {
    out.clear();
    uint16_t handle = 0;
    if (!DOS_OpenFile(upper_name, OPEN_READ, &handle)) {
        if (!lower_name || !DOS_OpenFile(lower_name, OPEN_READ, &handle)) return false;
    }
    uint8_t buf[8192];
    for (;;) {
        uint16_t n = sizeof(buf);
        if (!DOS_ReadFile(handle, buf, &n) || n == 0) break;
        out.insert(out.end(), buf, buf + n);
        if (out.size() >= max_bytes) break;
    }
    DOS_CloseFile(handle);
    return !out.empty();
}

bool LoadAutomapAssetsFromDos() {
    g_rt.automap_world.Clear();
    std::vector<uint8_t> map_b, chunks_b, tidx_b, mtiles_b, pal_b;
    if (!ReadDosWholeFile("MAP", "map", map_b, 64 * 1024)) return false;
    if (!ReadDosWholeFile("CHUNKS", "chunks", chunks_b, 128 * 1024)) return false;
    ReadDosWholeFile("TILEINDX.VGA", "tileindx.vga", tidx_b, 16 * 1024);
    ReadDosWholeFile("MAPTILES.VGA", "maptiles.vga", mtiles_b, 256 * 1024);
    if (g_rt.prof.game_id == "md") {
        ReadDosWholeFile("MDPAL", "mdpal", pal_b, 4096);
    } else {
        ReadDosWholeFile("SEPAL", "sepal", pal_b, 4096);
    }
    if (g_rt.automap_world.LoadFromBuffers(
            map_b.data(), map_b.size(),
            chunks_b.data(), chunks_b.size(),
            tidx_b.empty() ? nullptr : tidx_b.data(), tidx_b.size(),
            mtiles_b.empty() ? nullptr : mtiles_b.data(), mtiles_b.size(),
            pal_b.empty() ? nullptr : pal_b.data(), pal_b.size())) {
        g_rt.Log("Loaded Automap world assets (MAP=" + std::to_string(map_b.size()) +
                 " CHUNKS=" + std::to_string(chunks_b.size()) +
                 " MAPTILES=" + std::to_string(mtiles_b.size()) + ")");
        return true;
    }
    return false;
}

bool IsStackableObjType(uint16_t obj_typ) {
    if (g_rt.prof.game_id == "se") {
        static const uint16_t kSeStack[48] = {
            0x24,0x2D,0x29,0x36,0x37,0x38,0x48,0x46,0x49,0x4A,0x66,0x67,0x68,0x69,0x6C,0x6D,
            0x6E,0xD2,0x84,0x2C,0x85,0x73,0x78,0x7B,0x81,0x89,0xB4,0x82,0xC0,0x86,0x8B,0x8C,
            0xBF,0xCC,0xCE,0xD6,0x5D,0x30,0x0A,0x2F,0x1A,0x89,0xF0,0xD3,0xFC,0x1B,0xD0,0x45
        };
        for (uint16_t t : kSeStack) if (t == obj_typ) return true;
        return false;
    } else {
        static const uint16_t kMdStack[21] = {
            0x39,0x3A,0x3B,0x3C,0x3F,0x40,0x7C,0x6B,0x6D,0x83,0x49,0x4A,0x4B,0x4D,0x1C1,0x18,
            0x84,0x9E,0x7A,0x4C,0x144
        };
        for (uint16_t t : kMdStack) if (t == obj_typ) return true;
        return false;
    }
}

std::string LookupObjDisplayNameZh(int16_t obj_num, bool *out_is_party = nullptr) {
    if (out_is_party) *out_is_party = false;
    if (obj_num < 0 || g_rt.dgroup_seg == 0) return {};
    const bool is_md = (g_rt.prof.game_id == "md");

    /* 1. Party members (exact GetObjectString priority) */
    if (is_md && obj_num == 0) {
        if (out_is_party) *out_is_party = true;
        std::string nm = ReadPartyMemberNameZh(0);
        if (!nm.empty()) return nm;
    }
    if (obj_num < 0x10) {
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz > 8) psz = 8;
        for (int i = 0; i < psz; ++i) {
            if (int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)))) == obj_num) {
                if (out_is_party) *out_is_party = true;
                std::string nm = ReadPartyMemberNameZh(i);
                if (!nm.empty()) return nm;
                break;
            }
        }
    }

    /* 2. Confirmed NPCs (TalkFlags[npc] & 1): display real Chinese name instead of generic "男子/女子" */
    if (obj_num >= 2 && obj_num < 256 && g_rt.prof.ds_TalkFlags != 0) {
        int eff_id = int(obj_num);
        if (is_md && eff_id == 0x67) {
            uint8_t tf67 = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TalkFlags + 0x67)));
            if ((tf67 & 0x04) == 0) eff_id = 0x6d; /* Preserve MD disguise spoiler guard */
        }
        uint8_t tf = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TalkFlags + eff_id)));
        if ((tf & 0x01) != 0) {
            /* Prefer TALK.LZC canonical name translated via pack */
            std::string en_nm = g_rt.talk_names.LookupNpcEn(eff_id);
            if (!en_nm.empty()) {
                std::string zh_nm;
                if (g_rt.pack.LookupUi(1, en_nm, zh_nm) || g_rt.pack.LookupObject(-1, en_nm, zh_nm)) {
                    return zh_nm;
                }
                if (eff_id >= 0x40) {
                    if (g_rt.pack.LookupUi(1, "a " + en_nm, zh_nm) || g_rt.pack.LookupObject(-1, "a " + en_nm, zh_nm)) {
                        return zh_nm;
                    }
                }
            }
            /* Fallback: name recorded in Adventure Journal (covers dynamic/named SE villagers) */
            for (const auto &jn : g_rt.journal_npcs) {
                if (jn.npc_id == eff_id && !jn.name_zh.empty() && jn.name_zh.rfind("人物 #", 0) != 0) {
                    return jn.name_zh;
                }
            }
            if (!en_nm.empty()) return en_nm;
        }
    }

    if (!g_rt.look_table.IsLoaded() || g_rt.prof.ds_BaseTile == 0) return {};
    uint16_t bt_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_BaseTile));
    uint16_t bt_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_BaseTile + 2)));
    if (bt_seg == 0) return {};

    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    if (obj_num < 256 && g_rt.prof.ds_OrigShapeType != 0) {
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + obj_num)));
        if ((nst & 0x14) != 0) {
            uint16_t os_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_OrigShapeType));
            uint16_t os_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_OrigShapeType + 2)));
            if (os_seg != 0) {
                uint16_t oshape = mem_readw(PhysMake(os_seg, uint16_t(os_off + obj_num * 2)));
                if ((oshape & 0x3FF) != 0) shape = oshape;
            }
        }
    }
    uint16_t obj_typ = shape & 0x3FF;
    uint16_t obj_frm = (shape >> 10) & 0x3F;
    if (obj_typ == 0) return {};

    uint16_t base_tile = mem_readw(PhysMake(bt_seg, uint16_t(bt_off + obj_typ * 2)));
    uint16_t tile_id = uint16_t(base_tile + obj_frm);
    std::string raw_en = g_rt.look_table.LookupTile(tile_id);
    if (raw_en.empty()) return {};

    /* Trim whitespace-only LOOK.LZC placeholders */
    bool only_ws = true;
    for (char c : raw_en) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') { only_ws = false; break; }
    }
    if (only_ws) return {};

    std::string zh;
    if (g_rt.pack.LookupObject(int(tile_id), raw_en, zh) && !zh.empty()) {
        return zh;
    }
    std::string clean_en = CleanLookLzcSingular(raw_en);
    if (!clean_en.empty() && g_rt.pack.LookupObject(-1, clean_en, zh) && !zh.empty()) {
        return zh;
    }
    return clean_en.empty() ? raw_en : clean_en;
}

/* ---- Verified Guest Object Type Predicates, Weights & Container Link Helpers ---- */

bool IsContainerObjType(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        static const uint16_t kMdCont[15] = {
            0x50,0x51,0x52,0x53,0x55,0x56,0x57,0x59,0x130,0x8b,0x155,0x101,0x68,0x11c,0x11d
        };
        for (uint16_t t : kMdCont) if (t == typ) return true;
        return false;
    } else {
        static const uint16_t kSeCont[10] = {
            0x3b,0x3c,0x102,0xb5,0xbc,0xb7,0xb6,0xb8,0x61,0xf9
        };
        for (uint16_t t : kSeCont) if (t == typ) return true;
        return false;
    }
}

/* True ONLY when container is genuinely locked or nailed shut (cannot open by hand). */
bool IsContainerStrictlyLocked(int16_t obj_num) {
    if (obj_num < 0 || g_rt.dgroup_seg == 0) return false;
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    uint16_t typ = shape & 0x3FFu;
    uint16_t frm = (shape >> 10) & 0x3Fu;
    if (g_rt.prof.game_id == "md") {
        /* Exact MD UseChest rule (useact3.c:976): frame == 2 is nailed shut or locked. */
        return (typ < 0x151 && frm == 2);
    }
    return false;
}

/* True when container lid is merely closed & unlocked (frame == 1 -> hand-openable without spilling!). */
bool IsContainerClosedUnlocked(int16_t obj_num) {
    if (obj_num < 0 || g_rt.dgroup_seg == 0) return false;
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    uint16_t typ = shape & 0x3FFu;
    uint16_t frm = (shape >> 10) & 0x3Fu;
    if (g_rt.prof.game_id == "md") {
        return (typ < 0x151 && frm == 1);
    } else {
        return (typ == 0xbc && frm == 1);
    }
}

bool IsContainerLockedOrClosed(int16_t obj_num) {
    return IsContainerStrictlyLocked(obj_num) || IsContainerClosedUnlocked(obj_num);
}

bool CanDepositIntoContainerType(uint16_t typ) {
    if (!IsContainerObjType(typ)) return false;
    if (g_rt.prof.game_id == "md") {
        return typ != 0x101 && typ != 0x155; /* not hole / corpse */
    }
    return typ != 0xf9; /* not corpse */
}

bool IsUsableObjType(uint16_t typ) {
    if (g_rt.prof.game_id == "se") {
        static const uint16_t kSeUsable[84] = {
            0x3e,0x2f,0x12e,0x133,0xd6,0x69,0x6e,0xd5,0x67,0xa,
            0x6a,0xea,0x5d,0x6f,0xc5,0xa1,0x66,0x68,0x6b,0x6c,
            0x6d,0x2b,0x71,0x52,0x4f,0x50,0x51,0x72,0xf0,0x78,
            0x3f,0x113,0xcf,0xc0,0x3d,0xbc,0xd8,0x83,0xad,0xd4,
            0x5e,0x6,0x3c,0xcc,0xf7,0xfc,0xdd,0x94,0x2c,0x34,
            0x19,0xd9,0x5f,0xa5,0x6e,0x88,0x77,0xbe,0x3b,0x31,
            0x33,0x14,0x2a,0x16,0x89,0xe9,0xed,0x32,0x1d,0x5c,
            0x86,0xbf,0xd0,0xd1,0x56,0x58,0x57,0x8f,0xb1,0xe5,
            0x101,0xf2,0xba,0xfe
        };
        for (uint16_t t : kSeUsable) if (t == typ) return true;
        return false;
    } else {
        /* All 120 verified MD UseObjects[] with action != 0xff (including UseWrongTool hints like 0x1ab hatch) */
        static const uint16_t kMdUsable[] = {
            0x11b,0x1b9,0x32,0x33,0x1a2,0x68,0x2d,0x1c7,0x1c0,0x57,
            0x143,0x94,0xeb,0x53,0x130,0x4d,0xa0,0x4b,0xc7,0xb8,
            0x7c,0x71,0x6f,0x14d,0xde,0x1bc,0x118,0x120,0x14b,0x1b8,
            0x11a,0x79,0x90,0xf1,0x98,0xb5,0xe7,0x77,0x1ab,0x93,
            0x1aa,0xf0,0x43,0x128,0x1bb,0x36,0x75,0x72,0x70,0x76,
            0x74,0x6e,0xc4,0x110,0x125,0x11c,0x111,0x107,0x108,0x10b,
            0x147,0xf2,0x105,0x37,0xe3,0x58,0x96,0x6b,0x97,0x55,
            0x73,0x83,0xd4,0x144,0x4a,0x1ca,0x41,0xa5,0x35,0x191,
            0x18f,0x66,0x1c1,0x7b,0x1ba,0x4e,0x14c,0x26,0xc,0x48,
            0xf3,0x47,0x60,0x199,0x1a5,0x42,0x34,0xb3,0x4c,0x11e,
            0x5e,0x8a,0x137,0x138,0x19b,0x6a,0x49,0x119,0xce,0x6c,
            0x88,0x6d,0x13a,0xdc,0x81,0x80,0x56,0x9d,0x9e,0x87
        };
        for (uint16_t t : kMdUsable) if (t == typ) return true;
        return false;
    }
}

bool IsWeightPer10ObjType(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        static const uint16_t kMdW10[18] = {
            0x39,0x3a,0x3b,0x3c,0x3f,0x40,0x5b,0x5d,0x5c,0x6b,0x83,0x49,0x4a,0x4b,0x4d,0x14b,0x18,0x84
        };
        for (uint16_t t : kMdW10) if (t == typ) return true;
        return false;
    } else {
        /* Exact SE status.c WeightPer10Types[17] (C_0E13_057F) */
        static const uint16_t kSeW10[17] = {
            0x29,0x36,0x37,0x38,0x47,0x40,0x49,0x4a,0x7b,0x81,0x82,0x86,0xbf,0x45,0x78,0x48,0x30
        };
        for (uint16_t t : kSeW10) if (t == typ) return true;
        return false;
    }
}

bool IsPushableObjType(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        return typ == 0x19a || typ == 0x10c || typ == 0x1b9;
    }
    return false;
}

bool IsEquipableObjType(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        /* Exact MD objtype.c STAT_GetEquipSlot (C_100B_02C0) */
        if ((typ >= 1 && typ <= 0x0f) || (typ >= 0x11 && typ <= 0x17) ||
            (typ >= 0x19 && typ <= 0x1e) || (typ >= 0x21 && typ <= 0x27) ||
            typ == 0xea || typ == 0x5a) return true;
        static const uint16_t kMdHand[] = {
            0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0x34,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x191,
            0xf0,0xf1,0x139,0xa2,0xa1,0x28,
            0x29,0x2a,0x31,0x32,0x33,0x36,0x37,0x38,0x10,0xf2,0x81,0x105,0x88,0x66,
            0x6d,0x6f,0x71,0x73,0x75,0x6e,0x70,0x72,0x74,0x76
        };
        for (uint16_t t : kMdHand) if (t == typ) return true;
        return false;
    } else {
        /* Exact SE status.c STAT_GetEquipSlot (C_0E13_04C3) + OneHandedTypes[22] */
        static const uint16_t kSeEquip[] = {
            /* Neck (1) */
            0x54,0x55,0x87,
            /* Chest (4) */
            0x07,0x08,0x09,
            /* Two-handed (8) */
            0x1f,0x20,0x22,0x28,0x32,0x5e,0x76,0x80,0x83,0xaf,0xd4,
            /* Left hand (5) */
            0x02,0x0d,0x0e,0x0f,0x43,
            /* Right hand (2, OneHandedTypes[22], incl. 0x2c knife!) */
            0x01,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x21,0x25,0x27,0x2c,0x34,0x77,0x89,0xb1,0xd0,
            0xce,0xf0,0x15,0x8a,0xd1,0xf1
        };
        for (uint16_t t : kSeEquip) if (t == typ) return true;
        return false;
    }
}

/* Exact equipment slot from SE status.c STAT_GetEquipSlot / MD objtype.c STAT_GetEquipSlot.
 * Returns: 0 head, 1 neck, 2 right hand, 3 gloves/rfinger, 4 chest, 5 left hand,
 *          6 pants/lfinger, 7 feet, 8 two-handed, or -1 if not equipable. */
int GetObjEquipSlot(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        if (typ >= 1 && typ <= 5) return 0;
        if ((typ >= 6 && typ <= 8) || typ == 0xea) return 1;
        if (typ >= 9 && typ <= 0x0f) return 7;
        if ((typ >= 0x11 && typ <= 0x17) || typ == 0x5a) return 4;
        if (typ >= 0x19 && typ <= 0x1e) return 6;
        if (typ >= 0x21 && typ <= 0x27) return 3;
        static const uint16_t kMd2H[22] = {
            0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0x34,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x191,
            0xf0,0xf1,0x139,0xa2,0xa1,0x28
        };
        for (uint16_t t : kMd2H) if (t == typ) return 8;
        static const uint16_t kMd1H[14] = {
            0x29,0x2a,0x31,0x32,0x33,0x36,0x37,0x38,0x10,0xf2,0x81,0x105,0x88,0x66
        };
        for (uint16_t t : kMd1H) if (t == typ) return 2;
        static const uint16_t kMdLH[10] = {
            0x6d,0x6f,0x71,0x73,0x75,0x6e,0x70,0x72,0x74,0x76
        };
        for (uint16_t t : kMdLH) if (t == typ) return 5;
        return -1;
    } else {
        if (typ == 0x54 || typ == 0x55 || typ == 0x87) return 1;
        if (typ == 7 || typ == 8 || typ == 9) return 4;
        if (typ == 0x1f || typ == 0x20 || typ == 0x22 || typ == 0x28 ||
            typ == 0x32 || typ == 0x5e || typ == 0x76 || typ == 0x80 ||
            typ == 0x83 || typ == 0xaf || typ == 0xd4) return 8;
        if (typ == 2 || typ == 0x0d || typ == 0x0e || typ == 0x0f || typ == 0x43) return 5;
        static const uint16_t kSe1H[22] = {
            0x01,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x21,0x25,0x27,0x2c,0x34,0x77,0x89,0xb1,0xd0,
            0xce,0xf0,0x15,0x8a,0xd1,0xf1
        };
        for (uint16_t t : kSe1H) if (t == typ) return 2;
        return -1;
    }
}

const char *EquipSlotLabelZh(int slot) {
    bool is_md = (g_rt.prof.game_id == "md");
    switch (slot) {
        case 0: return "頭部";
        case 1: return "頸部";
        case 2: return "單手";
        case 3: return is_md ? "手部" : "右戒";
        case 4: return "軀幹";
        case 5: return is_md ? "左手" : "副手";
        case 6: return is_md ? "腿部" : "左戒";
        case 7: return "足部";
        case 8: return "雙手";
        default: return "";
    }
}

/* Exact weapon max damage from SE combat.c GetDamagePoints / MD objtype.c GetDamagePoints (-1 if non-weapon). */
int GetObjDamagePoints(int16_t obj_num) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return -1;
    uint16_t typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2))) & 0x3FFu;
    if (g_rt.prof.game_id == "md") {
        static const uint16_t kMdWep[32] = {
            0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0x31,0x32,0x33,0x34,0x36,0x37,0x38,0x41,
            0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x191,0xf0,0xf1,0x66,0x81,0x105,0x139,0x28,0x10
        };
        static const uint8_t kMdDmg[32] = {
            15,18,20,30,30,45,8,12,15,20,10,25,10,20,25,15,
            8,10,10,15,12,20,10,12,20,15,12,60,60,254,1,30
        };
        for (int i = 0; i < 32; ++i) if (kMdWep[i] == typ) return int(kMdDmg[i]);
        return -1;
    } else {
        if (typ == 0x15 && g_rt.prof.ds_Amount != 0) {
            uint8_t qual = uint8_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + obj_num * 2))) >> 8);
            if (qual == 1) return 40;
        }
        static const uint16_t kSeWep[27] = {
            0x01,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1f,0x20,0x21,0x22,0x25,0x27,0x28,0x2c,0x32,
            0x76,0x77,0x80,0x89,0x8a,0xaf,0xf0,0xf1,0x15,0xd1,0x5e
        };
        static const uint8_t kSeDmg[27] = {
            10, 7, 5,10, 6, 8, 6, 8, 2,12,11,14, 4,35, 7,25,
            15, 6, 3,15,15, 3, 3, 3, 5, 5, 6
        };
        for (int i = 0; i < 27; ++i) if (kSeWep[i] == typ) return int(kSeDmg[i]);
        return -1;
    }
}

/* Exact weapon range from SE combat.c __GetWeaponRange / MD objtype.c GetWeaponRange (1 = melee). */
int GetObjWeaponRange(int16_t obj_num) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return 1;
    uint16_t typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2))) & 0x3FFu;
    if (g_rt.prof.game_id == "md") {
        static const uint16_t kMdRngT[18] = {
            0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0xf0,0xf1,0x81,0x105,0x139,0x28,0x16e,0x182,
            0x16c,0x180
        };
        static const uint8_t kMdRngV[18] = {4,5,4,9,9,9,4,5,6,6,2,2,9,6,3,4,3,2};
        for (int i = 0; i < 18; ++i) if (kMdRngT[i] == typ) return int(kMdRngV[i]);
        return 1;
    } else {
        if (typ == 0x15 && g_rt.prof.ds_Amount != 0) {
            uint8_t qual = uint8_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + obj_num * 2))) >> 8);
            if (qual == 1) return 7;
        }
        static const uint16_t kSeRngT[14] = {
            0x1a,0x1b,0x32,0x89,0x8a,0x1f,0x20,0x25,0x27,0x28,0x01,0x2c,0xf0,0xf1
        };
        static const uint8_t kSeRngV[14] = {6,4,7,6,6,6,4,7,4,8,5,4,6,6};
        for (int i = 0; i < 14; ++i) if (kSeRngT[i] == typ) return int(kSeRngV[i]);
        return 1;
    }
}

/* Exact armor protection points from SE combat.c GetArmorPoints / MD objtype.c GetArmorPoints. */
int GetObjArmorPoints(uint16_t typ) {
    if (g_rt.prof.game_id == "md") {
        static const uint16_t kMdArmT[14] = {0x3,0x4,0xb,0xe,0xd,0x15,0x16,0x17,0x1b,0x1e,0x22,0x24,0x26,0x27};
        static const uint8_t  kMdArmV[14] = {1,2,1,3,2,1,2,2,1,3,1,2,1,3};
        for (int i = 0; i < 14; ++i) if (kMdArmT[i] == typ) return int(kMdArmV[i]);
        return 0;
    } else {
        static const uint16_t kSeArmT[8] = {7,8,9,0x43,2,0xd,0xe,0xf};
        static const uint8_t  kSeArmV[8] = {1,3,2,7,4,1,2,3};
        for (int i = 0; i < 8; ++i) if (kSeArmT[i] == typ) return int(kSeArmV[i]);
        return 0;
    }
}

/* Exact MD warmth value from objtype.c GetWarmth (0 in SE). */
int GetObjWarmthPoints(uint16_t typ) {
    if (g_rt.prof.game_id != "md") return 0;
    static const uint16_t kMdWarmT[34] = {
        0x1,0x2,0x3,0x4,0x5,0x6,0x7,0x8,0x9,0xa,0xb,0xe,0xd,0x11,0x12,0x13,
        0x14,0x15,0x16,0x17,0x5a,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x21,0x22,0x23,0x24,0x25,
        0x26,0x27
    };
    static const uint8_t kMdWarmV[34] = {
        1,2,3,3,2,1,1,2,1,1,2,4,3,2,3,3,
        4,4,3,5,12,2,2,2,3,3,3,1,1,1,2,3,
        1,3
    };
    for (int i = 0; i < 34; ++i) if (kMdWarmT[i] == typ) return int(kMdWarmV[i]);
    return 0;
}

uint8_t ReadGuestTypeWeightRaw(uint16_t obj_typ) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_TypeWeight == 0) return 0;
    uint16_t tw_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TypeWeight));
    uint16_t tw_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TypeWeight + 2)));
    if (tw_seg == 0) return 0;
    return mem_readb(PhysMake(tw_seg, uint16_t(tw_off + obj_typ)));
}

int GetGuestObjWeightTenths(int16_t obj_num) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return 0;
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    uint16_t typ = shape & 0x3FFu;
    if (typ == 0) return 0;
    int tw = int(ReadGuestTypeWeightRaw(typ));
    if (tw == 0xFF) return 255;
    int qty = 1;
    if (IsStackableObjType(typ) && g_rt.prof.ds_Amount != 0) {
        qty = int(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + obj_num * 2))) & 0xFFu);
        if (qty <= 0) qty = 1;
    }
    if (IsWeightPer10ObjType(typ)) {
        return (tw * qty) / 10;
    }
    return tw * qty;
}

bool IsTakeableMapObj(int16_t obj_num) {
    if (obj_num < 0x100 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return false;
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    uint16_t typ = shape & 0x3FFu;
    if (typ == 0) return false;
    uint8_t tw = ReadGuestTypeWeightRaw(typ);
    if (tw == 0xFF) return false;
    return (tw > 0) || IsWeightPer10ObjType(typ);
}

int16_t GuestGetAssoc(int16_t obj_num) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return -1;
    return int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + obj_num * 3))));
}

void GuestSetAssoc(int16_t obj_num, int16_t owner) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return;
    PhysPt pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + obj_num * 3));
    mem_writew(pt, uint16_t(owner));
    mem_writeb(pt + 2, 0);
}

void GuestSetXYZ(int16_t obj_num, int wx, int wy, int wz) {
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0) return;
    PhysPt pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + obj_num * 3));
    uint8_t b0 = uint8_t(wx & 0xFF);
    uint8_t b1 = uint8_t(((wx >> 8) & 0x03) | ((wy & 0x3F) << 2));
    uint8_t b2 = uint8_t(((wy >> 6) & 0x0F) | ((wz & 0x0F) << 4));
    mem_writeb(pt + 0, b0);
    mem_writeb(pt + 1, b1);
    mem_writeb(pt + 2, b2);
}

bool GuestIsInside(int16_t child, int16_t ancestor) {
    if (child < 0 || child >= 2048 || ancestor < 0 || g_rt.dgroup_seg == 0) return false;
    int16_t cur = child;
    for (int hop = 0; hop < 32; ++hop) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        if ((ost & 0x18u) == 0) return false;
        int16_t par = GuestGetAssoc(cur);
        if (par == ancestor) return true;
        if (par < 0 || par >= 2048 || par == cur) return false;
        cur = par;
    }
    return false;
}

int16_t GuestLastOfSubtree(int16_t root_obj) {
    if (root_obj < 0 || root_obj >= 2048 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return root_obj;
    int16_t last = root_obj;
    for (int guard = 0; guard < 1024; ++guard) {
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + last * 2))));
        if (nxt < 0 || nxt >= 2048 || nxt == last) break;
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + nxt)));
        if ((ost & 0x18u) == 0 || !GuestIsInside(nxt, root_obj)) break;
        last = nxt;
    }
    return last;
}

std::vector<int16_t> CollectDirectChildren(int16_t owner_obj, bool skip_equipped) {
    std::vector<int16_t> out;
    if (owner_obj < 0 || owner_obj >= 2048 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return out;
    int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + owner_obj * 2))));
    for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        uint8_t cu = ost & 0x18u;
        if (cu == 0) break; /* reached next LOCXYZ map object */
        if (GuestGetAssoc(cur) == owner_obj) {
            uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cur * 2)));
            if ((shape & 0x3FFu) != 0) {
                if (!skip_equipped || cu != 0x18u) {
                    out.push_back(cur);
                }
            }
        }
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
        if (nxt == cur) break;
        cur = nxt;
    }
    return out;
}

int ComputeActorWeightTenths(int16_t npc_obj) {
    if (npc_obj < 0 || npc_obj >= 256 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return 0;
    int total = 0;
    int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + npc_obj * 2))));
    for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        if ((ost & 0x18u) == 0 || !GuestIsInside(cur, npc_obj)) break;
        total += GetGuestObjWeightTenths(cur);
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
        if (nxt == cur) break;
        cur = nxt;
    }
    return total;
}

int GetSubtreeWeightTenths(int16_t root_obj) {
    if (root_obj < 0 || root_obj >= 2048 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return 0;
    int total = GetGuestObjWeightTenths(root_obj);
    int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + root_obj * 2))));
    for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        if ((ost & 0x18u) == 0 || !GuestIsInside(cur, root_obj)) break;
        total += GetGuestObjWeightTenths(cur);
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
        if (nxt == cur) break;
        cur = nxt;
    }
    return total;
}

bool CanPutItemInContainer(int16_t container_obj, int16_t item_obj) {
    if (container_obj < 0 || item_obj < 0x100 || container_obj == item_obj || g_rt.dgroup_seg == 0) return false;
    if (GuestIsInside(container_obj, item_obj)) return false;
    uint16_t cont_typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + container_obj * 2))) & 0x3FFu;
    uint16_t item_typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2))) & 0x3FFu;
    if (!CanDepositIntoContainerType(cont_typ)) return false;
    if (IsContainerLockedOrClosed(container_obj)) return false;
    if (IsContainerObjType(item_typ)) return false;
    auto existing = CollectDirectChildren(container_obj, false);
    if (existing.size() >= 16) return false;
    if (g_rt.prof.game_id == "se" && (cont_typ == 0x3b || cont_typ == 0x3c || cont_typ == 0x61)) {
        static const uint16_t kSeSmall[11] = {0x36,0x37,0x38,0x5d,0x6c,0x6d,0x7b,0x81,0x82,0xcc,0xa};
        bool ok = false;
        for (uint16_t t : kSeSmall) if (t == item_typ) { ok = true; break; }
        if (!ok) return false;
        if (cont_typ == 0x61 && !existing.empty()) {
            uint16_t first_typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + existing[0] * 2))) & 0x3FFu;
            if (first_typ != item_typ) return false;
        }
    }
    return true;
}

/* Read TileFlag (0x40=DoubleV, 0x80=DoubleH) & TileFlag2 (0x10=IsTileIg) for an object's current tile. */
void ReadGuestObjTileFlags(int16_t obj_num, uint8_t &out_tf1, uint8_t &out_tf2) {
    out_tf1 = 0;
    out_tf2 = 0;
    if (obj_num < 0 || obj_num >= 2048 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_BaseTile == 0) return;
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj_num * 2)));
    uint16_t typ = shape & 0x3FFu;
    uint16_t frm = (shape >> 10) & 0x3Fu;
    if (typ == 0) return;
    uint16_t bt_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_BaseTile));
    uint16_t bt_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_BaseTile + 2)));
    if (bt_seg == 0) return;
    uint16_t tile = uint16_t(mem_readw(PhysMake(bt_seg, uint16_t(bt_off + typ * 2))) + frm);
    if (tile >= 2048) return;
    if (g_rt.prof.ds_TileFlag != 0) {
        uint16_t f_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TileFlag));
        uint16_t f_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TileFlag + 2)));
        if (f_seg != 0) out_tf1 = mem_readb(PhysMake(f_seg, uint16_t(f_off + tile)));
    }
    if (g_rt.prof.ds_TileFlag2 != 0) {
        uint16_t f_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TileFlag2));
        uint16_t f_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TileFlag2 + 2)));
        if (f_seg != 0) out_tf2 = mem_readb(PhysMake(f_seg, uint16_t(f_off + tile)));
    }
}

/* Safely move an unequipped item between an NPC/container and another owner (exact InsertObj relink). */
bool RelinkItemIntoOwner(int16_t item_obj, int16_t old_owner, int16_t new_owner, uint8_t new_coord_use) {
    if (item_obj < 0x100 || old_owner < 0 || new_owner < 0 || old_owner == new_owner ||
        g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return false;
    uint8_t item_ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + item_obj)));
    if ((item_ost & 0x18u) == 0 || (item_ost & 0x18u) == 0x18u) return false; /* must be non-map, non-equipped */
    if (GuestGetAssoc(item_obj) != old_owner) return false;

    int16_t prev = old_owner;
    bool found = false;
    for (int guard = 0; guard < 1024; ++guard) {
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + prev * 2))));
        if (nxt == item_obj) { found = true; break; }
        if (nxt < 0 || nxt >= 2048 || nxt == prev) break;
        uint8_t nost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + nxt)));
        if ((nost & 0x18u) == 0) break;
        prev = nxt;
    }
    if (!found) return false;

    int16_t item_last = GuestLastOfSubtree(item_obj);
    int16_t after_item = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + item_last * 2))));
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + prev * 2)), uint16_t(after_item));

    int16_t new_head = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + new_owner * 2))));
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + item_last * 2)), uint16_t(new_head));
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + new_owner * 2)), uint16_t(item_obj));

    uint8_t next_ost = uint8_t((item_ost & ~0x18u) | (new_coord_use & 0x18u));
    next_ost |= 0x01u; /* SetOkToGet / Au */
    mem_writeb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + item_obj)), next_ost);
    GuestSetAssoc(item_obj, new_owner);

    /* MD InsertObj rule: a lit candle (0x5b) unlights to 0x62 when placed in inventory/container */
    if (g_rt.prof.game_id == "md") {
        PhysPt sh_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2));
        uint16_t sh = mem_readw(sh_pt);
        if ((sh & 0x3FFu) == 0x5Bu) {
            mem_writew(sh_pt, uint16_t((sh & 0xFC00u) | 0x62u));
        }
    }

    if (g_rt.prof.ds_StatusDirty != 0) {
        mem_writeb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDirty), 1);
    }
    return true;
}

/* Force DOS CON_getch() to immediately execute RefreshStatus() -> STAT_ShowInventory(StatusMember)
 * without passing a game turn, so VGA icons, InvenSlotObj[0..15], and weights sync instantaneously! */
void TriggerGuestStatusRefresh() {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return;
    if (g_rt.prof.ds_StatusDirty != 0) {
        mem_writeb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDirty), 1);
    }
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) return;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0) return;
    if (mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode)) != 0) return;
    if (mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)) != 0) return;
    const bool is_md = (g_rt.prof.game_id == "md");
    if (is_md && g_rt.prof.ds_GameFlags != 0 &&
        (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u) != 0) {
        return; /* In Dream World */
    }
    uint8_t sd = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
    int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if ((sd == 0x92 || sd == 0x90) && st_mem >= 0 && st_mem < psz && st_mem < 8) {
        /* F1..F8 (0x3B00..0x4200) -> CON_getch() keeps current view & calls RefreshStatus() in-place! */
        BIOS_AddKeyToBuffer(uint16_t((0x3B + st_mem) << 8));
    }
}

/* ---- Active Actor Facing Direction & Turn-In-Place Helpers (SE / MD Verified) ---- */

int16_t GetActiveActorObj() {
    if (g_rt.dgroup_seg == 0) return -1;
    const bool is_md = (g_rt.prof.game_id == "md");
    if (is_md && g_rt.prof.ds_GameFlags != 0 &&
        (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u) != 0) {
        return 0; /* Dream Avatar is always obj 0 in MD Dream World */
    }
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (active >= psz) return 0; /* SE vehicle / raft */
    if (active < 0 || active >= 8) active = 0;
    return int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + active))));
}

int ReadGuestActorFacingDir(int16_t actor) {
    if (actor < 0 || actor >= 256 || g_rt.dgroup_seg == 0) return 0;
    if (g_rt.prof.ds_NPCFlag != 0) {
        uint16_t f_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_NPCFlag));
        uint16_t f_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCFlag + 2)));
        if (f_seg != 0) {
            return int(mem_readb(PhysMake(f_seg, uint16_t(f_off + actor))) & 7u);
        }
    }
    uint16_t sh = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + actor * 2)));
    return (((sh >> 12) & 3u) << 1);
}

/* Immediately turn the active character to face 8-way direction `dir` (0=N..7=NW),
 * updating both NPCFlag[actor] & humanoid sprite frame even when movement is blocked! */
void TurnActiveActorToward(int dir) {
    if (dir < 0 || dir > 7 || !g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return;
    int16_t actor = GetActiveActorObj();
    if (actor < 0 || actor >= 256) return;

    /* 1. Update 8-way direction bits (0..2) in far NPCFlag[actor] */
    if (g_rt.prof.ds_NPCFlag != 0) {
        uint16_t f_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_NPCFlag));
        uint16_t f_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCFlag + 2)));
        if (f_seg != 0) {
            PhysPt fpt = PhysMake(f_seg, uint16_t(f_off + actor));
            uint8_t cur = mem_readb(fpt);
            mem_writeb(fpt, uint8_t((cur & ~7u) | uint8_t(dir & 7)));
        }
    }

    /* 2. Update humanoid sprite facing frame (exact FACE_TOWARD from SE & MD npctrack.c) */
    PhysPt sh_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + actor * 2));
    uint16_t sh = mem_readw(sh_pt);
    uint16_t typ = sh & 0x3FFu;
    uint16_t frm = (sh >> 10) & 0x3Fu;
    const bool is_md = (g_rt.prof.game_id == "md");
    bool is_humanoid = is_md ? (typ >= 0x156u && typ <= 0x166u)
                             : ((typ >= 0x136u && typ <= 0x146u) || typ == 0x12Du);
    if (is_humanoid) {
        int cur_dir_fram = int((frm >> 2) & 3u);
        int dir_fram = cur_dir_fram;
        if ((dir & 1) == 0) {
            dir_fram = (dir >> 1) & 3;
        } else if ((((dir >> 1) - dir_fram + 1) & 3) > 1) {
            dir_fram = (dir_fram + 2) & 3;
        }
        /* Only change sprite frame when actually turning to a new cardinal facing!
         * Never clobber DOS's live walk-stride sub-frame (0/1/2) while walking in the same direction. */
        if (dir_fram != cur_dir_fram) {
            int sub_frm = ((frm & 3u) == 3u) ? 3 : 1; /* keep sitting if seated, else crisp standing pose */
            uint16_t new_frm = uint16_t((dir_fram << 2) | sub_frm);
            mem_writew(sh_pt, uint16_t(typ | (new_frm << 10)));
            if (g_rt.prof.ds_VisibilityDirty != 0) {
                mem_writew(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_VisibilityDirty), 1);
            }
        }
    }
}

int SdlKeyToDir8(int sdl_sym) {
    switch (sdl_sym) {
        case 273: case 0x40000052: case 264: case 0x40000060: return 0; /* Up / KP_8 */
        case 280: case 0x4000004B: case 265: case 0x40000061: return 1; /* PgUp / KP_9 */
        case 275: case 0x4000004F: case 262: case 0x4000005E: return 2; /* Right / KP_6 */
        case 281: case 0x4000004E: case 259: case 0x4000005B: return 3; /* PgDn / KP_3 */
        case 274: case 0x40000051: case 258: case 0x4000005A: return 4; /* Down / KP_2 */
        case 279: case 0x4000004D: case 257: case 0x40000059: return 5; /* End / KP_1 */
        case 276: case 0x40000050: case 260: case 0x4000005C: return 6; /* Left / KP_4 */
        case 278: case 0x4000004A: case 263: case 0x4000005F: return 7; /* Home / KP_7 */
        default: return -1;
    }
}

/* ---- Host UTF-8 Filesystem Helpers (for Multi-Slot Save Manager) ---- */
#ifdef _WIN32
std::wstring Utf8ToWidePath(const std::string &u8) {
    if (u8.empty()) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), int(u8.size()), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring w(size_t(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), int(u8.size()), &w[0], wlen);
    return w;
}

bool HostDirExists(const std::string &path) {
    std::wstring w = Utf8ToWidePath(path);
    if (w.empty()) return false;
    DWORD attr = GetFileAttributesW(w.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

bool HostFileExists(const std::string &path) {
    std::wstring w = Utf8ToWidePath(path);
    if (w.empty()) return false;
    DWORD attr = GetFileAttributesW(w.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool HostEnsureDir(const std::string &path) {
    if (path.empty()) return false;
    if (HostDirExists(path)) return true;
    size_t pos = path.find_last_of("/\\");
    if (pos != std::string::npos && pos > 2) {
        HostEnsureDir(path.substr(0, pos));
    }
    std::wstring w = Utf8ToWidePath(path);
    return CreateDirectoryW(w.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool HostCopyFileOver(const std::string &src, const std::string &dst) {
    std::wstring ws = Utf8ToWidePath(src);
    std::wstring wd = Utf8ToWidePath(dst);
    if (ws.empty() || wd.empty()) return false;
    return CopyFileW(ws.c_str(), wd.c_str(), FALSE) != 0;
}

bool HostClearDirFiles(const std::string &dir) {
    if (!HostDirExists(dir)) return true;
    std::wstring pat = Utf8ToWidePath(dir + "\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        std::wstring full = Utf8ToWidePath(dir) + L"\\" + fd.cFileName;
        DeleteFileW(full.c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

int HostCopyDirFiles(const std::string &src_dir, const std::string &dst_dir, bool clear_dst_first) {
    if (!HostDirExists(src_dir)) return 0;
    if (!HostEnsureDir(dst_dir)) return 0;
    if (clear_dst_first) HostClearDirFiles(dst_dir);
    std::wstring pat = Utf8ToWidePath(src_dir + "\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int copied = 0;
    std::wstring wsrc = Utf8ToWidePath(src_dir);
    std::wstring wdst = Utf8ToWidePath(dst_dir);
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        std::wstring s = wsrc + L"\\" + fd.cFileName;
        std::wstring d = wdst + L"\\" + fd.cFileName;
        if (CopyFileW(s.c_str(), d.c_str(), FALSE) != 0) copied++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return copied;
}

bool HostDirHasFiles(const std::string &dir, std::string *out_newest_time = nullptr) {
    if (!HostDirExists(dir)) return false;
    std::wstring pat = Utf8ToWidePath(dir + "\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool any = false;
    FILETIME best_ft = {0, 0};
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        if (!any || CompareFileTime(&fd.ftLastWriteTime, &best_ft) > 0) {
            best_ft = fd.ftLastWriteTime;
        }
        any = true;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (any && out_newest_time) {
        FILETIME lft;
        SYSTEMTIME st;
        if (FileTimeToLocalFileTime(&best_ft, &lft) && FileTimeToSystemTime(&lft, &st)) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
                     int(st.wYear), int(st.wMonth), int(st.wDay), int(st.wHour), int(st.wMinute));
            *out_newest_time = buf;
        }
    }
    return any;
}
#else
bool HostDirExists(const std::string &path) {
    if (path.empty()) return false;
    struct stat st{};
    return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
}

bool HostFileExists(const std::string &path) {
    if (path.empty()) return false;
    struct stat st{};
    return (stat(path.c_str(), &st) == 0) && S_ISREG(st.st_mode);
}

bool HostEnsureDir(const std::string &path) {
    if (path.empty()) return false;
    if (HostDirExists(path)) return true;
    size_t pos = path.find_last_of("/\\");
    if (pos != std::string::npos && pos > 0) {
        HostEnsureDir(path.substr(0, pos));
    }
    return (mkdir(path.c_str(), 0755) == 0) || HostDirExists(path);
}

bool HostCopyFileOver(const std::string &src, const std::string &dst) {
    std::ifstream in(src, std::ios::in | std::ios::binary);
    if (!in) return false;
    std::ofstream out(dst, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out) return false;
    out << in.rdbuf();
    return out.good();
}

bool HostClearDirFiles(const std::string &dir) {
    if (!HostDirExists(dir)) return true;
    DIR *dp = opendir(dir.c_str());
    if (!dp) return true;
    while (struct dirent *ent = readdir(dp)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = dir + "/" + ent->d_name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            unlink(full.c_str());
        }
    }
    closedir(dp);
    return true;
}

int HostCopyDirFiles(const std::string &src_dir, const std::string &dst_dir, bool clear_dst_first) {
    if (!HostDirExists(src_dir)) return 0;
    if (!HostEnsureDir(dst_dir)) return 0;
    if (clear_dst_first) HostClearDirFiles(dst_dir);
    DIR *dp = opendir(src_dir.c_str());
    if (!dp) return 0;
    int copied = 0;
    while (struct dirent *ent = readdir(dp)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string s = src_dir + "/" + ent->d_name;
        struct stat st{};
        if (stat(s.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            if (HostCopyFileOver(s, dst_dir + "/" + ent->d_name)) copied++;
        }
    }
    closedir(dp);
    return copied;
}

bool HostDirHasFiles(const std::string &dir, std::string *out_newest_time = nullptr) {
    if (!HostDirExists(dir)) return false;
    DIR *dp = opendir(dir.c_str());
    if (!dp) return false;
    bool any = false;
    std::time_t best_t = 0;
    while (struct dirent *ent = readdir(dp)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = dir + "/" + ent->d_name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            if (!any || st.st_mtime > best_t) best_t = st.st_mtime;
            any = true;
        }
    }
    closedir(dp);
    if (any && out_newest_time) {
        std::tm tm_val{};
        localtime_r(&best_t, &tm_val);
        char buf[32];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
                 tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                 tm_val.tm_hour, tm_val.tm_min);
        *out_newest_time = buf;
    }
    return any;
}
#endif

std::string ResolveWorkDirHost() {
    std::string wd = GetEnvStr("WOU_ZH_WORK_DIR");
    if (!wd.empty()) return wd;
    std::string tp = ResolveTopicsFilePath();
    if (!tp.empty()) {
        size_t slash = tp.find_last_of("/\\");
        if (slash != std::string::npos) return tp.substr(0, slash);
    }
    return {};
}

void ResolveSavePaths() {
    if (!g_rt.save_dir_host.empty() && !g_rt.slots_root_host.empty()) return;
    std::string env_sd = GetEnvStr("WOU_ZH_SAVE_DIR");
    std::string wd = ResolveWorkDirHost();
    if (!env_sd.empty()) {
        g_rt.save_dir_host = env_sd;
    } else if (!wd.empty()) {
        const char *sub = (g_rt.prof.game_id == "md") ? "MARTIAN" : "SAVAGE";
        g_rt.save_dir_host = wd + "/" + sub + "/SAVEGAME";
    }
    if (!wd.empty()) {
        g_rt.slots_root_host = wd + "/WOU_SAVES";
    }
}

std::string SlotFolderName(int slot_id) {
    if (slot_id >= 1 && slot_id <= 6) return "slot_" + std::to_string(slot_id);
    if (slot_id == 7) return "auto_1";
    if (slot_id == 8) return "auto_2";
    return {};
}

std::string SlotDisplayTitle(int slot_id) {
    if (slot_id == 0) return "原版目前存檔";
    if (slot_id >= 1 && slot_id <= 6) return "存檔槽 " + std::to_string(slot_id);
    if (slot_id == 7) return "自動備份 1";
    if (slot_id == 8) return "自動備份 2";
    return "存檔";
}

std::string FormatNowTimestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char buf[32];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
             tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
             tm_val.tm_hour, tm_val.tm_min);
    return buf;
}

/* ---- Adventure Journal Persistence (journal.txt alongside discovered_topics.txt) ---- */

std::string ResolveJournalFilePath() {
    if (!g_rt.journal_file_path.empty()) return g_rt.journal_file_path;
    std::string wd = ResolveWorkDirHost();
    if (!wd.empty()) {
        g_rt.journal_file_path = wd + "/adventure_journal.txt";
        return g_rt.journal_file_path;
    }
    if (!g_rt.log_path.empty()) {
        size_t slash = g_rt.log_path.find_last_of("/\\");
        std::string dir = (slash != std::string::npos) ? g_rt.log_path.substr(0, slash + 1) : std::string();
        g_rt.journal_file_path = dir + "adventure_journal_" + g_rt.prof.game_id + ".txt";
        return g_rt.journal_file_path;
    }
    return {};
}

std::string EscapeJournalField(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\n' || c == '\r') out += " ";
        else if (c == '\t') out += " ";
        else out.push_back(c);
    }
    /* Collapse leading/trailing spaces */
    size_t a = 0;
    while (a < out.size() && out[a] == ' ') ++a;
    size_t b = out.size();
    while (b > a && out[b - 1] == ' ') --b;
    return out.substr(a, b - a);
}

void SaveJournal() {
    if (!g_rt.journal_dirty) return;
    std::string path = ResolveJournalFilePath();
    if (path.empty()) return;
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out) return;
    out << "# WOU_ZH_JOURNAL v1\n";
    for (const auto &npc : g_rt.journal_npcs) {
        for (const auto &ln : npc.lines) {
            out << npc.npc_id << "\t"
                << EscapeJournalField(npc.name_zh) << "\t"
                << EscapeJournalField(ln.time_tag) << "\t"
                << EscapeJournalField(ln.text) << "\n";
        }
    }
    g_rt.journal_dirty = false;
}

void LoadJournal() {
    g_rt.journal_npcs.clear();
    g_rt.journal_dirty = false;
    std::string path = ResolveJournalFilePath();
    if (path.empty()) return;
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        size_t t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        int npc_id = std::atoi(line.substr(0, t1).c_str());
        std::string name_zh = line.substr(t1 + 1, t2 - t1 - 1);
        std::string ttag = line.substr(t2 + 1, t3 - t2 - 1);
        std::string txt = line.substr(t3 + 1);
        if (name_zh.empty() || txt.empty()) continue;

        RuntimeState::JournalNpc *target = nullptr;
        for (auto &n : g_rt.journal_npcs) {
            if (n.npc_id == npc_id && n.name_zh == name_zh) {
                target = &n;
                break;
            }
        }
        if (!target) {
            if (g_rt.journal_npcs.size() >= 120) continue;
            g_rt.journal_npcs.push_back({npc_id, name_zh, ttag, {}});
            target = &g_rt.journal_npcs.back();
        }
        if (target->lines.size() < 40) {
            target->lines.push_back({ttag, txt});
            target->last_time = ttag;
        }
    }
    if (!g_rt.journal_npcs.empty()) {
        g_rt.Log("Loaded adventure journal (" + std::to_string(g_rt.journal_npcs.size()) + " NPCs): " + path);
    }
}

/* ---- Automap Fog-of-War Persistence & Live Exploration Tracking ---- */

std::string ResolveAutomapFowPath() {
    if (!g_rt.automap_fow_path.empty()) return g_rt.automap_fow_path;
    std::string wd = ResolveWorkDirHost();
    if (!wd.empty()) {
        g_rt.automap_fow_path = wd + "/automap_fow.bin";
        return g_rt.automap_fow_path;
    }
    if (!g_rt.log_path.empty()) {
        size_t slash = g_rt.log_path.find_last_of("/\\");
        std::string dir = (slash != std::string::npos) ? g_rt.log_path.substr(0, slash + 1) : std::string();
        g_rt.automap_fow_path = dir + "automap_fow_" + g_rt.prof.game_id + ".bin";
        return g_rt.automap_fow_path;
    }
    return {};
}

void SaveAutomapFow() {
    if (!g_rt.automap_fow_dirty) return;
    std::string path = ResolveAutomapFowPath();
    if (path.empty()) return;
    std::vector<uint8_t> blob = g_rt.automap_fow.Serialize();
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out) return;
    out.write(reinterpret_cast<const char *>(blob.data()), std::streamsize(blob.size()));
    g_rt.automap_fow_dirty = false;
    g_rt.automap_save_cooldown = 0;
}

void LoadAutomapFow() {
    g_rt.automap_fow.Clear();
    g_rt.automap_fow_dirty = false;
    g_rt.automap_last_x = g_rt.automap_last_y = g_rt.automap_last_z = -1;
    std::string path = ResolveAutomapFowPath();
    if (path.empty()) return;
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) return;
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (g_rt.automap_fow.Deserialize(buf.data(), buf.size())) {
        g_rt.Log("Loaded automap Fog-of-War: " + path);
    }
}

void UpdateAutomapFogFromGuest() {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return;
    if (!g_rt.automap_world.IsLoaded()) return;
    g_rt.automap_frame_tick++;
    /* Skip MD Dream World (different temporary map state) */
    if (g_rt.prof.game_id == "md" && g_rt.prof.ds_GameFlags != 0 &&
        (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u)) {
        return;
    }
    int16_t mx = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t my = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t mz = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    if (mz < 0 || mz >= AutomapWorld::kNumLevels) return;
    if (mx < 0 || my < 0 || (mx == 0 && my == 0)) return;
    if (mx != g_rt.automap_last_x || my != g_rt.automap_last_y || mz != g_rt.automap_last_z) {
        g_rt.automap_last_x = mx;
        g_rt.automap_last_y = my;
        g_rt.automap_last_z = mz;
        if (g_rt.automap_fow.RevealAround(mx, my, mz, 10)) {
            g_rt.automap_fow_dirty = true;
        }
    }
    if (g_rt.automap_fow_dirty) {
        if (++g_rt.automap_save_cooldown >= 300) {
            SaveAutomapFow();
        }
    }
}

std::string FormatMarsLatLonZh(int tx, int ty) {
    /* Exact MD UseSextant() formula (useact2.c:826-837) */
    int lon = ((tx & 0x3FF) - 0x200) * 360 / 1024;
    int lat = ((ty & 0x3FF) - 0x200) * 240 / 1024;
    const char *ns = (lat > 0) ? "南緯" : (lat < 0 ? "北緯" : "赤道");
    const char *ew = (lon == 180 || lon == -180 || lon == 0) ? "" : (lon < 0 ? "東經" : "西經");
    int alon = 180 - std::abs(lon);
    int alat = std::abs(lat);
    char buf[64];
    if (alat == 0) {
        snprintf(buf, sizeof(buf), "赤道 %s%d°", ew, alon);
    } else {
        snprintf(buf, sizeof(buf), "%s%d° %s%d°", ns, alat, ew, alon);
    }
    return buf;
}

void OpenAutomapOverlay() {
    SaveAutomapFow();
    int mx = 0, my = 0, mz = 0;
    if (g_rt.dgroup_seg != 0) {
        mx = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX))));
        my = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY))));
        mz = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ))));
    }
    if (mz < 0 || mz >= AutomapWorld::kNumLevels) mz = 0;
    int mask = (mz == 0) ? 0x3FF : 0xFF;
    g_rt.automap_fow.RevealAround(mx, my, mz, 10);
    auto &em = g_rt.esc_menu;
    em.page = RuntimeState::EscMenuPage::Automap;
    em.map_view_z = mz;
    em.map_center_x = mx & mask;
    em.map_center_y = my & mask;
    em.map_dragging = false;
    em.toast_frames = 0;
    em.toast_msg.clear();
}

void RecordJournalDialogue(int npc_id, const std::string &var_n_zh,
                           const std::vector<StyledTokenRun> &runs, bool is_intro_desc) {
    if (g_rt.is_launcher || runs.empty()) return;
    std::string plain;
    plain.reserve(256);
    for (const auto &r : runs) {
        if (r.style == SpanStyle::Keyword) {
            std::string clean_kw = ExtractZhOnlyFromKwLabel(r.utf8);
            plain += "「" + (clean_kw.empty() ? r.utf8 : clean_kw) + "」";
        } else {
            plain += r.utf8;
        }
    }
    plain = EscapeJournalField(plain);
    if (plain.size() < 6) return;
    if (is_intro_desc) plain = "〔外觀〕" + plain;

    std::string npc_name = var_n_zh;
    if (npc_name.empty() && npc_id >= 0 && npc_id < 256) {
        npc_name = LookupObjDisplayNameZh(int16_t(npc_id));
    }
    if (npc_name.empty()) {
        npc_name = "人物 #" + std::to_string(npc_id);
    }
    std::string ttag = FormatGameClockZh(true);

    /* Find existing NPC entry and move to front (most recently spoken first) */
    int found_idx = -1;
    for (size_t i = 0; i < g_rt.journal_npcs.size(); ++i) {
        if (g_rt.journal_npcs[i].npc_id == npc_id) {
            found_idx = int(i);
            break;
        }
    }
    if (found_idx < 0) {
        if (g_rt.journal_npcs.size() >= 120) g_rt.journal_npcs.pop_back();
        RuntimeState::JournalNpc entry;
        entry.npc_id = npc_id;
        entry.name_zh = npc_name;
        entry.last_time = ttag;
        entry.lines.push_back({ttag, plain});
        g_rt.journal_npcs.insert(g_rt.journal_npcs.begin(), std::move(entry));
        g_rt.journal_dirty = true;
        return;
    }

    auto entry = std::move(g_rt.journal_npcs[size_t(found_idx)]);
    g_rt.journal_npcs.erase(g_rt.journal_npcs.begin() + found_idx);
    if (!var_n_zh.empty()) entry.name_zh = var_n_zh;
    entry.last_time = ttag;
    /* Deduplicate identical consecutive or recent lines */
    bool dup = false;
    size_t check_from = (entry.lines.size() > 4) ? (entry.lines.size() - 4) : 0;
    for (size_t i = check_from; i < entry.lines.size(); ++i) {
        if (entry.lines[i].text == plain) { dup = true; break; }
    }
    if (!dup) {
        entry.lines.push_back({ttag, plain});
        if (entry.lines.size() > 40) {
            entry.lines.erase(entry.lines.begin());
        }
        g_rt.journal_dirty = true;
    }
    g_rt.journal_npcs.insert(g_rt.journal_npcs.begin(), std::move(entry));
}

void RefreshSaveSlotMetadata() {
    ResolveSavePaths();
    g_rt.cached_slots.clear();

    /* Slot 0: Native live SAVEGAME */
    RuntimeState::SaveSlotMeta live;
    live.slot_id = 0;
    live.title = SlotDisplayTitle(0);
    std::string live_ts;
    live.exists = !g_rt.save_dir_host.empty() && HostDirHasFiles(g_rt.save_dir_host, &live_ts);
    live.timestamp = live_ts;
    live.area_label = live.exists ? "原生單槽存檔（SAVEGAME）" : "尚無存檔";
    g_rt.cached_slots.push_back(std::move(live));

    /* Slots 1..6 (Manual) + 7..8 (Auto-Backup 1..2) */
    for (int sid = 1; sid <= 8; ++sid) {
        RuntimeState::SaveSlotMeta m;
        m.slot_id = sid;
        m.title = SlotDisplayTitle(sid);
        if (!g_rt.slots_root_host.empty()) {
            std::string sdir = g_rt.slots_root_host + "/" + SlotFolderName(sid);
            std::string sg_dir = sdir + "/SAVEGAME";
            std::string fallback_ts;
            if (HostDirHasFiles(sg_dir, &fallback_ts)) {
                m.exists = true;
                m.timestamp = fallback_ts;
                std::ifstream in(sdir + "/meta.txt", std::ios::in | std::ios::binary);
                std::string ln;
                while (in && std::getline(in, ln)) {
                    while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n')) ln.pop_back();
                    size_t eq = ln.find('=');
                    if (eq == std::string::npos) continue;
                    std::string k = ln.substr(0, eq);
                    std::string v = ln.substr(eq + 1);
                    if (k == "timestamp") m.timestamp = v;
                    else if (k == "leader") m.leader = v;
                    else if (k == "party_size") m.party_size = std::atoi(v.c_str());
                    else if (k == "map_x") m.map_x = std::atoi(v.c_str());
                    else if (k == "map_y") m.map_y = std::atoi(v.c_str());
                    else if (k == "map_z") m.map_z = std::atoi(v.c_str());
                    else if (k == "area") m.area_label = v;
                    else if (k == "game_time") m.game_time = v;
                }
            }
        }
        g_rt.cached_slots.push_back(std::move(m));
    }
}

bool MirrorSaveToSlot(int slot_id, bool also_rotate_auto) {
    ResolveSavePaths();
    if (g_rt.save_dir_host.empty() || g_rt.slots_root_host.empty()) return false;
    if (!HostDirExists(g_rt.save_dir_host)) return false;

    auto write_slot = [&](int target_sid) -> bool {
        std::string folder = SlotFolderName(target_sid);
        if (folder.empty()) return false;
        std::string sdir = g_rt.slots_root_host + "/" + folder;
        std::string sg_dst = sdir + "/SAVEGAME";
        if (!HostEnsureDir(sg_dst)) return false;
        int n = HostCopyDirFiles(g_rt.save_dir_host, sg_dst, true);
        if (n <= 0) return false;

        /* Snapshot topics, journal & automap FOW alongside the save slot */
        SaveDiscoveredTopics();
        SaveJournal();
        SaveAutomapFow();
        std::string tp = ResolveTopicsFilePath();
        if (!tp.empty() && HostFileExists(tp)) {
            HostCopyFileOver(tp, sdir + "/discovered_topics.txt");
        }
        std::string jp = ResolveJournalFilePath();
        if (!jp.empty() && HostFileExists(jp)) {
            HostCopyFileOver(jp, sdir + "/adventure_journal.txt");
        }
        std::string fp = ResolveAutomapFowPath();
        if (!fp.empty() && HostFileExists(fp)) {
            HostCopyFileOver(fp, sdir + "/automap_fow.bin");
        }

        /* Write rich UTF-8 metadata */
        int16_t mx = (g_rt.dgroup_seg != 0) ? int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX))) : 0;
        int16_t my = (g_rt.dgroup_seg != 0) ? int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY))) : 0;
        int16_t mz = (g_rt.dgroup_seg != 0) ? int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ))) : 0;
        int psz = (g_rt.dgroup_seg != 0) ? int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize))) : 1;
        if (psz < 1 || psz > 8) psz = 1;
        std::string leader = ReadPartyMemberNameZh(0);
        if (leader.empty()) leader = "聖者";
        std::ofstream mf(sdir + "/meta.txt", std::ios::out | std::ios::trunc | std::ios::binary);
        if (mf) {
            mf << "timestamp=" << FormatNowTimestamp() << "\n";
            mf << "leader=" << EscapeJournalField(leader) << "\n";
            mf << "party_size=" << psz << "\n";
            mf << "map_x=" << int(mx) << "\n";
            mf << "map_y=" << int(my) << "\n";
            mf << "map_z=" << int(mz) << "\n";
            mf << "area=" << FormatCurrentAreaLabelZh() << "\n";
            mf << "game_time=" << FormatGameClockZh(true) << "\n";
        }
        return true;
    };

    if (also_rotate_auto) {
        /* Rotate auto_1 -> auto_2 before writing new auto_1 */
        std::string a1 = g_rt.slots_root_host + "/auto_1";
        std::string a2 = g_rt.slots_root_host + "/auto_2";
        if (HostDirExists(a1 + "/SAVEGAME")) {
            HostCopyDirFiles(a1 + "/SAVEGAME", a2 + "/SAVEGAME", true);
            if (HostFileExists(a1 + "/meta.txt")) HostCopyFileOver(a1 + "/meta.txt", a2 + "/meta.txt");
            if (HostFileExists(a1 + "/discovered_topics.txt")) HostCopyFileOver(a1 + "/discovered_topics.txt", a2 + "/discovered_topics.txt");
            if (HostFileExists(a1 + "/adventure_journal.txt")) HostCopyFileOver(a1 + "/adventure_journal.txt", a2 + "/adventure_journal.txt");
            if (HostFileExists(a1 + "/automap_fow.bin")) HostCopyFileOver(a1 + "/automap_fow.bin", a2 + "/automap_fow.bin");
        }
        write_slot(7);
    }

    if (slot_id >= 1 && slot_id <= 8) {
        bool ok = write_slot(slot_id);
        if (ok) {
            g_rt.Log("MULTI_SAVE: mirrored SAVEGAME -> " + SlotFolderName(slot_id));
        }
        return ok;
    }
    return true;
}

bool RestoreSaveFromSlot(int slot_id) {
    if (slot_id == 0) return true; /* Live SAVEGAME already in place */
    ResolveSavePaths();
    if (g_rt.save_dir_host.empty() || g_rt.slots_root_host.empty()) return false;
    std::string folder = SlotFolderName(slot_id);
    if (folder.empty()) return false;
    std::string sdir = g_rt.slots_root_host + "/" + folder;
    std::string sg_src = sdir + "/SAVEGAME";
    if (!HostDirHasFiles(sg_src)) return false;

    /* Safety backup of current SAVEGAME before overwriting */
    if (HostDirHasFiles(g_rt.save_dir_host)) {
        HostCopyDirFiles(g_rt.save_dir_host, g_rt.slots_root_host + "/_pre_load_bak/SAVEGAME", true);
    }
    int n = HostCopyDirFiles(sg_src, g_rt.save_dir_host, true);
    if (n <= 0) return false;

    /* Restore matching topics & journal snapshots if present */
    std::string tp = ResolveTopicsFilePath();
    if (!tp.empty() && HostFileExists(sdir + "/discovered_topics.txt")) {
        HostCopyFileOver(sdir + "/discovered_topics.txt", tp);
        LoadDiscoveredTopics();
    }
    std::string jp = ResolveJournalFilePath();
    if (!jp.empty() && HostFileExists(sdir + "/adventure_journal.txt")) {
        HostCopyFileOver(sdir + "/adventure_journal.txt", jp);
        LoadJournal();
    }
    std::string fp = ResolveAutomapFowPath();
    if (!fp.empty() && HostFileExists(sdir + "/automap_fow.bin")) {
        HostCopyFileOver(sdir + "/automap_fow.bin", fp);
        LoadAutomapFow();
    }
    g_rt.Log("MULTI_LOAD: restored " + folder + " -> SAVEGAME (" + std::to_string(n) + " files)");
    return true;
}

void MarkConvTopicAsked(const std::string &en_raw) {
    std::string en = NormalizeTopicEnToken(en_raw);
    if (en.empty()) return;
    g_rt.conv_asked_stems.insert(en);
    if (en.size() > 4) g_rt.conv_asked_stems.insert(en.substr(0, 4));
}

bool TalkStemMatchesWord(const std::string &stem_lc, const std::string &word_lc) {
    if (stem_lc.empty() || word_lc.empty()) return false;
    /* Exact talkdr.c rule: str_i_compare(TalkKeyword, TalkInput, strlen(TalkKeyword)) */
    if (word_lc.size() >= stem_lc.size() && word_lc.compare(0, stem_lc.size(), stem_lc) == 0) {
        return true;
    }
    /* Also allow 4-char discovered stem to match longer TalkKeyword if both share 4-char prefix */
    if (stem_lc.size() >= 4 && word_lc.size() >= 4 && stem_lc.compare(0, 4, word_lc, 0, 4) == 0) {
        return true;
    }
    return false;
}

const std::vector<std::vector<std::string>> &ScanCurrentNpcKeyBlocks() {
    static const std::vector<std::vector<std::string>> kEmpty;
    if (g_rt.is_launcher || g_rt.dgroup_seg == 0) return kEmpty;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0) return kEmpty;

    uint16_t tpc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
    int npc_id = int(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkNpcs)));
    if (tpc == 0 || tpc >= 16380) return kEmpty;

    if (npc_id == g_rt.last_topic_scan_npc && tpc == g_rt.last_topic_scan_pc) {
        return g_rt.cached_npc_key_blocks;
    }
    g_rt.last_topic_scan_npc = npc_id;
    g_rt.last_topic_scan_pc = tpc;
    g_rt.topic_bar_page = 0;
    g_rt.cached_npc_key_blocks.clear();
    g_rt.cached_npc_has_name = false;
    g_rt.cached_npc_has_job = false;
    g_rt.cached_npc_has_bye = false;
    g_rt.cached_npc_has_yes_no = false;

    uint16_t tb_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf));
    uint16_t tb_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TalkBuf + 2)));
    if (tb_seg == 0) return kEmpty;
    PhysPt base = PhysMake(tb_seg, tb_off);

    /* Only show topic pills on OP_ASKTOP (0xF7) keyword prompts — never on OP_GETSTR / OP_GETINT */
    if (mem_readb(base + PhysPt(tpc - 1)) != 0xF7) return kEmpty;

    bool saw_yes = false;
    bool saw_no = false;
    auto inspect_token = [&](const std::string &raw, std::vector<std::string> &stems, bool &is_wildcard) {
        if (raw == "*") {
            is_wildcard = true;
            return;
        }
        std::string norm = NormalizeTopicEnToken(raw);
        if (norm.empty()) return;
        if (norm == "name") { g_rt.cached_npc_has_name = true; return; }
        if (norm == "job")  { g_rt.cached_npc_has_job = true; return; }
        if (norm == "bye")  { g_rt.cached_npc_has_bye = true; return; }
        if (norm == "y" || norm == "yes") { saw_yes = true; return; }
        if (norm == "n" || norm == "no")  { saw_no = true; return; }
        if (!IsBasicOrHiddenTopic(norm)) stems.push_back(norm);
    };

    uint32_t p = tpc;
    int guard_blocks = 0;
    while (p < 16380 && guard_blocks < 96) {
        uint8_t op = mem_readb(base + PhysPt(p));
        if (op == 0xFF || op == 0xF7 || op == 0xF8 || op == 0xF9 || op == 0xFA || op == 0xFB || op == 0xFC) {
            break;
        }
        if (op == 0xB0 /* OP_GOTO */) {
            p += 5;
            continue;
        }
        if (op == 0xD3 /* OP_BYTE */) { p += 2; continue; }
        if (op == 0xD4 /* OP_WORD */) { p += 3; continue; }
        if (op == 0xEF /* OP_KEY */) {
            ++p;
            ++guard_blocks;
            std::vector<std::string> stems;
            std::string cur;
            bool is_wildcard = false;
            while (p < 16380) {
                uint8_t ch = mem_readb(base + PhysPt(p));
                if (ch == 0xF6 /* OP_RES */ || ch == 0xFF || ch == 0xEE) break;
                ++p;
                if (ch == ',') {
                    inspect_token(cur, stems, is_wildcard);
                    cur.clear();
                } else if (ch >= 0x20 && ch < 0x7F) {
                    cur.push_back(char(ch));
                }
            }
            if (!cur.empty()) {
                inspect_token(cur, stems, is_wildcard);
            }
            if (is_wildcard) {
                /* Catch-all "*" is ALWAYS the final OP_KEY of the current OP_ASKTOP menu */
                break;
            }
            if (!stems.empty()) {
                g_rt.cached_npc_key_blocks.push_back(std::move(stems));
            }
            /* Skip OP_RES body identically to talkdr.c TALK_MatchKeywords */
            int sub_guard = 0;
            while (p < 16380 && sub_guard < 4096) {
                ++sub_guard;
                uint8_t bop = mem_readb(base + PhysPt(p++));
                if (bop == 0xB0 /* OP_GOTO */) {
                    p += 4;
                } else if (bop == 0xD3 /* OP_BYTE */) {
                    p += 1;
                } else if (bop == 0xD4 /* OP_WORD */) {
                    p += 2;
                } else if (bop == 0xEF /* OP_KEY */ || bop == 0xFF /* OP_SCRIPT_MARK */) {
                    --p;
                    break;
                } else if (bop == 0xEE /* OP_ENDRES */) {
                    break;
                }
            }
            continue;
        }
        ++p;
    }
    g_rt.cached_npc_has_yes_no = (saw_yes && saw_no);
    return g_rt.cached_npc_key_blocks;
}

struct MatchedTopicPill {
    std::string label_zh;
    std::string send_en;
    bool asked = false;
    bool is_basic = false;
};

std::vector<MatchedTopicPill> BuildMatchedTopicPills(bool &out_pin_bye, bool &out_has_clues) {
    out_pin_bye = false;
    out_has_clues = false;
    std::vector<MatchedTopicPill> unasked_clues, asked_clues;
    std::vector<MatchedTopicPill> unasked_basics, asked_basics;

    const auto &blocks = ScanCurrentNpcKeyBlocks();
    bool is_main_talk = (g_rt.cached_npc_has_name || g_rt.cached_npc_has_job || g_rt.cached_npc_has_bye);
    bool has_yn = g_rt.cached_npc_has_yes_no;

    /* Dedicated OP_ASKTOP Yes/No sub-prompt: show ONLY 是 / 否 */
    if (has_yn && !is_main_talk) {
        return {
            {"是", "yes", false, true},
            {"否", "no", false, true},
        };
    }

    if (g_rt.topic_bar_mode != RuntimeState::TopicBarMode::Off && !blocks.empty()) {
        std::unordered_set<std::string> seen_labels;
        std::unordered_set<std::string> seen_send;

        for (const auto &stems : blocks) {
            std::string chosen_en;
            std::string chosen_zh;

            /* 1. Try matching against player's Discovered Topics notebook (prefer most recently learned) */
            for (size_t di = g_rt.discovered_topics.size(); di > 0; --di) {
                const auto &dt = g_rt.discovered_topics[di - 1];
                bool hit = false;
                for (const auto &st : stems) {
                    if (TalkStemMatchesWord(st, dt.en_kw)) {
                        hit = true;
                        break;
                    }
                }
                if (hit) {
                    chosen_en = dt.en_kw;
                    chosen_zh = dt.zh_label;
                    if (!HasNonAsciiBytes(chosen_zh)) {
                        std::string mapped;
                        if (g_rt.aliases.LookupDisplayZh(dt.en_kw, mapped)) chosen_zh = mapped;
                    }
                    break;
                }
            }

            /* 2. In AllNpc Assist mode, also expose unmatched general NPC topics with Chinese display labels */
            if (chosen_en.empty() && g_rt.topic_bar_mode == RuntimeState::TopicBarMode::AllNpc) {
                std::string best_stem;
                std::string best_zh;
                for (const auto &st : stems) {
                    std::string mapped;
                    if (g_rt.aliases.LookupDisplayZh(st, mapped)) {
                        best_stem = st;
                        best_zh = mapped;
                        break;
                    }
                }
                if (best_stem.empty()) {
                    for (const auto &st : stems) {
                        if (st.size() > best_stem.size()) best_stem = st;
                    }
                    best_zh = best_stem;
                    if (!best_zh.empty() && best_zh[0] >= 'a' && best_zh[0] <= 'z') {
                        best_zh[0] = char(best_zh[0] - 'a' + 'A');
                    }
                }
                chosen_en = best_stem;
                chosen_zh = best_zh;
            }

            if (chosen_en.empty() || chosen_zh.empty()) continue;
            if (seen_labels.count(chosen_zh) || seen_send.count(chosen_en)) continue;
            seen_labels.insert(chosen_zh);
            seen_send.insert(chosen_en);

            bool was_asked = false;
            for (const auto &st : stems) {
                for (const auto &ak : g_rt.conv_asked_stems) {
                    if (TalkStemMatchesWord(st, ak)) {
                        was_asked = true;
                        break;
                    }
                }
                if (was_asked) break;
            }
            if (was_asked) asked_clues.push_back({chosen_zh, chosen_en, true, false});
            else unasked_clues.push_back({chosen_zh, chosen_en, false, false});
        }
    }

    out_has_clues = (!unasked_clues.empty() || !asked_clues.empty());

    if (is_main_talk) {
        out_pin_bye = true;
        auto push_basic = [&](const char *lbl, const char *kw) {
            bool asked = (g_rt.conv_asked_stems.count(kw) > 0);
            if (asked) asked_basics.push_back({lbl, kw, true, true});
            else unasked_basics.push_back({lbl, kw, false, true});
        };
        if (g_rt.cached_npc_has_name) push_basic("姓名", "name");
        if (g_rt.cached_npc_has_job)  push_basic("職業", "job");
        if (has_yn) {
            unasked_basics.push_back({"是", "yes", false, true});
            unasked_basics.push_back({"否", "no", false, true});
        }
    }

    /* Order: unasked clues -> unasked basic (name/job/yes/no) -> asked clues -> asked basic */
    std::vector<MatchedTopicPill> out;
    out.reserve(unasked_clues.size() + unasked_basics.size() + asked_clues.size() + asked_basics.size());
    out.insert(out.end(), unasked_clues.begin(), unasked_clues.end());
    out.insert(out.end(), unasked_basics.begin(), unasked_basics.end());
    out.insert(out.end(), asked_clues.begin(), asked_clues.end());
    out.insert(out.end(), asked_basics.begin(), asked_basics.end());
    return out;
}

void SyncWindowGeom(int widx, const ClipSnapshot &clip) {
    if (widx < 0 || widx > 3) return;
    auto &w = g_rt.win[widx];
    w.origin_x = clip.ox;
    w.origin_y = clip.oy;
    w.cols = clip.cols;
    w.rows = clip.rows;
    w.bg_pal = clip.bg;
    w.fg_pal = uint8_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_ColorText)) & 0xFF);
    w.red_pal = uint8_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_ColorRed)) & 0xFF);
    w.prompt_pal = (g_rt.prof.game_id == "se")
                       ? uint8_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_ColorPrompt)) & 0xFF)
                       : 1; /* MD blue/dark-accent */
}

int LayoutPxSize() {
    /* Reference layout at 2x (640x400): 14px glyph inside 16px line cell.
     * At 4x (1280x800), we render using 28px native FreeType glyphs at 2x coordinates! */
    return 14;
}

int WindowInnerWidth2x(int widx) {
    if (widx == 2) return 18 * 16 - 16; /* 272px inside 288px window (reserves right margin for scrollbar) */
    if (widx == 3) return 16 * 16 - 4; /* 252px inside 256px window */
    if (widx == 1) return 16 * 16;
    return 640;
}

bool CheckVroommStatus(const char *tag) {
    if (!g_rt.prof.has_vroomm || g_rt.stub_talkdr_seg == 0) return false;
    PhysPt hdr = PhysMake(g_rt.stub_talkdr_seg, 0);
    uint16_t loaded_seg = mem_readw(hdr + 0x10);
    uint16_t gen = mem_readw(hdr + 0x1A);
    if (loaded_seg != g_rt.last_vroomm_talkdr_seg || gen != g_rt.last_vroomm_talkdr_gen) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "VROOMM_TRACK [%s] stub=%04X loaded_seg %04X->%04X gen %04X->%04X",
                 tag, g_rt.stub_talkdr_seg,
                 g_rt.last_vroomm_talkdr_seg, loaded_seg,
                 g_rt.last_vroomm_talkdr_gen, gen);
        g_rt.Log(buf);
        g_rt.last_vroomm_talkdr_seg = loaded_seg;
        g_rt.last_vroomm_talkdr_gen = gen;
        g_rt.vroomm_reload_events++;
        return true;
    }
    return false;
}

/* Strip WOU single-char escape markers for clean English fallback display when a line isn't in pack */
std::string FormatRawEnglishFallback(const std::string &raw, const TokenContext &ctx) {
    std::string out;
    out.reserve(raw.size() + 16);
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '$' && i + 1 < raw.size()) {
            char k = char(std::toupper(static_cast<unsigned char>(raw[i + 1])));
            if (k == 'P') { out += ctx.var_P; ++i; continue; }
            if (k == 'N') { out += ctx.var_N; ++i; continue; }
            if (k == 'G') { out += ctx.var_G; ++i; continue; }
            if (k == 'Y') { out += ctx.var_Y; ++i; continue; }
            if (k == 'Z') { out += ctx.var_Z; ++i; continue; }
        } else if (c == '#' && i + 1 < raw.size()) {
            char k = raw[i + 1];
            if (k >= '0' && k <= '9') { out += std::to_string(ctx.var_int[k - '0']); ++i; continue; }
        } else if (c == '@' || c == '*' || c == '`' || c == '&' || c == '\\' || c == '/') {
            continue;
        }
        if (uint8_t(c) >= 32 || c == '\n') out.push_back(c);
    }
    return out;
}

/* ============================================================================
 * 5. Semantic Event Handlers
 * ============================================================================ */

void HandleTalkScriptChar() {
    g_rt.win2_waiting_pause = false;
    g_rt.win2_last_digit_prompt_pc = 0xFFFF;
    ClipSnapshot clip = ReadCurrentClip();
    if (clip.win_idx != 2) return;
    SyncWindowGeom(2, clip);
    CheckVroommStatus("CON_putch");

    uint16_t talk_pc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
    if (talk_pc == 0) return;
    uint16_t cur_pc = uint16_t(talk_pc - 1);

    /* If we are still inside the same script text run, preserve suppression & paging guard */
    if (cur_pc >= g_rt.active_run_start && cur_pc < g_rt.active_run_end) {
        if (g_rt.active_run_committed) {
            /* Keep English line counter from prematurely firing --More-- when Chinese is shorter */
            PhysPt lbm_pt = PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_LinesBeforeMore);
            uint16_t lbm = mem_readw(lbm_pt);
            if (g_rt.zh_lines_since_pause < 14 && lbm <= 1) {
                mem_writew(lbm_pt, 4);
            }
        }
        return;
    }

    /* New script text run! Read TalkBuf[cur_pc .. next opcode >= 0x80] */
    uint16_t tb_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf));
    uint16_t tb_seg = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf + 2));
    if (tb_seg == 0) return;

    /* RAM-only hotfix for famous 1990 Origin Systems SE bug: Tristia (NPC 51) script has
     * "\xEFsex,,lust,love\xF6" at 0x08BF where the double comma ",," creates an empty keyword ""
     * that hijacks "bye" and all subsequent keywords. Replacing with same-length "sex,loves,lust"
     * in RAM fixes the loop cleanly with 0 bytes modified on disk. */
    if (g_rt.prof.game_id == "se") {
        int cur_npc = int(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkNpcs)));
        if (cur_npc == 51) {
            static const char kBugSig[17] = "\xEFsex,,lust,love\xF6";
            bool sig_ok = true;
            for (int i = 0; i < 16; ++i) {
                if (mem_readb(PhysMake(tb_seg, uint16_t(tb_off + 0x08BF + i))) != uint8_t(kBugSig[i])) {
                    sig_ok = false;
                    break;
                }
            }
            if (sig_ok) {
                static const char kFix[14] = {'s','e','x',',','l','o','v','e','s',',','l','u','s','t'};
                for (int i = 0; i < 14; ++i) {
                    mem_writeb(PhysMake(tb_seg, uint16_t(tb_off + 0x08C0 + i)), uint8_t(kFix[i]));
                }
                g_rt.Log("HOTFIX_RAM: patched SE Tristia (npc=51) original 1990 'sex,,lust,love' double-comma bug");
            }
        }
    }

    std::string raw_run;
    raw_run.reserve(256);
    uint16_t scan = cur_pc;
    for (int k = 0; k < 1024; ++k) {
        uint8_t b = mem_readb(PhysMake(tb_seg, uint16_t(tb_off + scan)));
        if (b == 0 || b >= 0x80) break;
        raw_run.push_back(char(b));
        ++scan;
    }
    if (raw_run.empty()) return;

    g_rt.active_run_start = cur_pc;
    g_rt.active_run_end = scan;

    /* Ignore pure whitespace/newline runs if window 2 isn't active yet */
    bool only_ws = true;
    for (char c : raw_run) {
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t' && c != '&') {
            only_ws = false;
            break;
        }
    }
    if (only_ws) {
        g_rt.active_run_committed = g_rt.win[2].active;
        g_rt.suppress_win2_script = g_rt.win[2].active;
        return;
    }

    int npc_id = int(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkNpcs)));
    int script_npc_id = npc_id;
    if (mem_readb(PhysMake(tb_seg, tb_off)) == 0xFF) {
        script_npc_id = int(mem_readb(PhysMake(tb_seg, uint16_t(tb_off + 1))));
    }
    TokenContext ctx = ReadLiveTokenContext();
    std::string zh_tmpl;
    bool hit = g_rt.pack.LookupDialogue(npc_id, cur_pc, raw_run, zh_tmpl);
    if (!hit && script_npc_id != npc_id) {
        hit = g_rt.pack.LookupDialogue(script_npc_id, cur_pc, raw_run, zh_tmpl);
    }

    auto measurer = g_rt.font.MakeMeasurer(LayoutPxSize());
    const bool had_prefix = !g_rt.win2_pending_prefix.empty();
    if (hit) {
        std::string combined = zh_tmpl;
        if (had_prefix) {
            while (!combined.empty() && (combined.front() == '\n' || combined.front() == '\r')) {
                combined.erase(combined.begin());
            }
            combined = g_rt.win2_pending_prefix + combined;
        }
        auto runs = ExpandTemplateToRuns(combined, ctx, SpanStyle::Normal);
        CommitResult cr = ValidateAndLayout(runs, WindowInnerWidth2x(2), measurer);
        if (cr.committed) {
            for (const auto &run : runs) {
                if (run.style == SpanStyle::Keyword && !run.en_keyword.empty()) {
                    RecordDiscoveredTopic(run.en_keyword, run.utf8);
                }
            }
            RecordJournalDialogue(npc_id, ctx.var_N, runs, had_prefix);
            g_rt.win2_pending_prefix.clear();
            if (!had_prefix && !g_rt.win2_pending_speaker_tag.empty()) {
                std::string spk_tag = "【" + g_rt.win2_pending_speaker_tag + "】";
                g_rt.win2_pending_speaker_tag.clear();
                CommitResult scr = ValidateAndLayout({{spk_tag, SpanStyle::Prompt}}, WindowInnerWidth2x(2), measurer);
                if (scr.committed && !scr.lines.empty()) {
                    if (!g_rt.win[2].lines.empty() && !g_rt.win[2].lines.back().chars.empty()) {
                        g_rt.win[2].AppendLines({StyledLine{}}, false);
                        g_rt.zh_lines_since_pause += 1;
                    }
                    g_rt.win[2].AppendLines(scr.lines, false);
                    g_rt.zh_lines_since_pause += int(scr.lines.size());
                    /* Strip leading blank lines from spoken reply so it sits snugly under 【角色名】 */
                    while (cr.lines.size() > 1 && cr.lines.front().chars.empty()) {
                        cr.lines.erase(cr.lines.begin());
                    }
                }
            }
            g_rt.win[2].AppendLines(cr.lines, false);
            g_rt.zh_lines_since_pause += int(cr.lines.size());
            /* Preserve the original blank paragraph separator after "You see <NPC description>." */
            if (had_prefix && !cr.lines.empty() && !cr.lines.back().chars.empty()) {
                g_rt.win[2].AppendLines({StyledLine{}}, false);
                g_rt.zh_lines_since_pause += 1;
            }
            g_rt.active_run_committed = true;
            g_rt.suppress_win2_script = true;
            g_rt.stat_dlg_hits++;

            /* Paging sync: if Chinese already filled >= 14 lines since last pause, let guest pause cleanly */
            PhysPt lbm_pt = PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_LinesBeforeMore);
            if (g_rt.zh_lines_since_pause < 14) {
                if (mem_readw(lbm_pt) <= 2) mem_writew(lbm_pt, 6);
            }
            char lbuf[160];
            snprintf(lbuf, sizeof(lbuf), "DLG_COMMIT npc=%d pc=%04X lines=%zu",
                     npc_id, cur_pc, cr.lines.size());
            g_rt.Log(lbuf);
            return;
        } else {
            g_rt.Log("DLG_GATE_REJECT (" + cr.reject_reason + ") -> fallback English");
        }
    }

    /* Untranslated or gate-rejected: safe English fallback! */
    g_rt.stat_dlg_misses++;
    if (g_rt.win[2].active || had_prefix) {
        /* Keep mixed conversation tidy in high-res overlay with zero overlap */
        std::string en_clean = FormatRawEnglishFallback(raw_run, ctx);
        if (had_prefix) {
            g_rt.win2_pending_prefix.clear();
            en_clean = "You see " + en_clean;
        }
        if (!en_clean.empty()) {
            CommitResult cr = ValidateAndLayout({{en_clean, SpanStyle::Normal}},
                                                WindowInnerWidth2x(2), measurer);
            if (cr.committed) {
                for (auto &ln : cr.lines) ln.is_english_fallback = true;
                g_rt.win[2].AppendLines(cr.lines, false);
                if (had_prefix && !cr.lines.empty() && !cr.lines.back().chars.empty()) {
                    g_rt.win[2].AppendLines({StyledLine{}}, false);
                }
                g_rt.active_run_committed = true;
                g_rt.suppress_win2_script = true;
                return;
            }
        }
    }
    /* Pure VGA English fallback (zero suppression) */
    g_rt.active_run_committed = false;
    g_rt.suppress_win2_script = false;
}

void HandleConPrintf() {
    uint16_t cur_ss = SegValue(ss);
    uint16_t cur_sp = reg_sp;
    PhysPt sp_pt = PhysMake(cur_ss, cur_sp);

    g_rt.printf_ret_ip = mem_readw(sp_pt + 0);
    g_rt.printf_ret_cs = mem_readw(sp_pt + 2);
    uint16_t fmt_off = mem_readw(sp_pt + 4);
    uint16_t fmt_seg = mem_readw(sp_pt + 6);
    std::string fmt = ReadGuestCString(fmt_seg, fmt_off, 180);

    ClipSnapshot clip = ReadCurrentClip();
    g_rt.in_con_printf = true;
    g_rt.printf_win = clip.win_idx;
    g_rt.suppress_printf = false;

    if (clip.win_idx < 1 || clip.win_idx > 3) return;
    SyncWindowGeom(clip.win_idx, clip);

    /* Optional near char* first argument for %s formats (96 bytes supports 80-char MDTEXT.LZC lines) */
    std::string arg0_s;
    if (fmt.find("%s") != std::string::npos) {
        uint16_t a0 = mem_readw(sp_pt + 8);
        if (a0 != 0) arg0_s = ReadGuestCString(g_rt.dgroup_seg, a0, 96);
    }

    auto measurer = g_rt.font.MakeMeasurer(LayoutPxSize());

    /* ---- Window 2: Conversation & MD Book/Affidavit (UseRead) UI strings ---- */
    if (clip.win_idx == 2) {
        auto flush_book_para = [&]() {
            if (g_rt.win2_book_para.empty()) return;
            TokenContext ctx = ReadLiveTokenContext();
            auto runs = ExpandTemplateToRuns(g_rt.win2_book_para, ctx, SpanStyle::Normal);
            CommitResult cr = ValidateAndLayout(runs, WindowInnerWidth2x(2), measurer);
            if (cr.committed) {
                g_rt.win[2].AppendLines(cr.lines, false);
                g_rt.zh_lines_since_pause += int(cr.lines.size());
            }
            g_rt.win2_book_para.clear();
        };

        if (fmt == "\nYou say:") {
            g_rt.win2_waiting_pause = false;
            flush_book_para();
            g_rt.win2_pending_prefix.clear();
            g_rt.win2_pending_speaker_tag.clear();
            std::string zh;
            if (!g_rt.pack.LookupUi(2, fmt, zh)) zh = "你說：";
            while (!zh.empty() && zh[0] == '\n') zh.erase(zh.begin());
            CommitResult cr = ValidateAndLayout({{zh, SpanStyle::Prompt}}, WindowInnerWidth2x(2), measurer);
            if (cr.committed) {
                /* Add a subtle blank spacer line if previous line wasn't empty */
                if (!g_rt.win[2].lines.empty() && !g_rt.win[2].lines.back().chars.empty()) {
                    g_rt.win[2].AppendLines({StyledLine{}}, false);
                }
                g_rt.win[2].AppendLines(cr.lines, false);
                g_rt.win[2].input_echo.clear();
                g_rt.win[2].show_cursor = true;
                g_rt.suppress_printf = true;
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt.find("Press any key") != std::string::npos) {
            flush_book_para();
            std::string zh;
            if (!g_rt.pack.LookupUi(2, fmt, zh) && !g_rt.pack.LookupUi(3, fmt, zh)) zh = "請按任意鍵繼續……";
            while (!zh.empty() && zh[0] == '\n') zh.erase(zh.begin());
            CommitResult cr = ValidateAndLayout({{zh, SpanStyle::Prompt}}, WindowInnerWidth2x(2), measurer);
            if (cr.committed) {
                g_rt.win[2].AppendLines({StyledLine{}}, false);
                g_rt.win[2].AppendLines(cr.lines, false);
                g_rt.win[2].input_echo.clear();
                g_rt.win[2].show_cursor = false;
                g_rt.suppress_printf = true;
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "You see ") {
            std::string zh;
            if (g_rt.pack.LookupUi(2, fmt, zh)) {
                /* Buffer inline prefix so it merges seamlessly with the NPC description run */
                g_rt.win2_pending_prefix = zh;
                g_rt.win[2].active = true;
                g_rt.suppress_printf = true;
                g_rt.stat_ui_hits++;
            }
            return;
        }

        /* MD UseRead (books in MDTEXT.LZC & Affidavit when ds_IsInConversation == 0) */
        uint8_t in_conv = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation));
        if (in_conv == 0) {
            if (fmt == "%s" && !arg0_s.empty()) {
                if (arg0_s == "\r\n" || arg0_s == "\n") {
                    flush_book_para();
                    if (g_rt.win[2].active && !g_rt.win[2].lines.empty() && !g_rt.win[2].lines.back().chars.empty()) {
                        g_rt.win[2].AppendLines({StyledLine{}}, false);
                    }
                    g_rt.suppress_printf = true;
                    return;
                }
                if (arg0_s == "*\r\n" || arg0_s == "*\n" || arg0_s == "*") {
                    flush_book_para();
                    g_rt.zh_lines_since_pause = 0;
                    g_rt.suppress_printf = true;
                    return;
                }
                std::string zh_book;
                if (g_rt.pack.LookupUi(2, arg0_s, zh_book)) {
                    bool flush_now = (!zh_book.empty() && zh_book.back() == '\n');
                    while (!zh_book.empty() && (zh_book.back() == '\n' || zh_book.back() == '\r')) zh_book.pop_back();
                    g_rt.win2_book_para += zh_book;
                    g_rt.win[2].active = true;
                    g_rt.suppress_printf = true;
                    g_rt.stat_ui_hits++;
                    if (flush_now) flush_book_para();
                    /* Guard LinesBeforeMore for books */
                    PhysPt lbm_pt = PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_LinesBeforeMore);
                    if (g_rt.zh_lines_since_pause < 14 && mem_readw(lbm_pt) <= 1) {
                        mem_writew(lbm_pt, 4);
                    }
                    return;
                }
            } else if (fmt == "\n*" || fmt == "*") {
                flush_book_para();
                g_rt.zh_lines_since_pause = 0;
                g_rt.suppress_printf = true;
                return;
            } else if (fmt != "\n" && fmt != "\n\n") {
                std::string zh_w2;
                if (g_rt.pack.LookupUi(2, fmt, zh_w2) || g_rt.pack.LookupUi(3, fmt, zh_w2)) {
                    bool flush_now = (!fmt.empty() && fmt.back() == '\n') || (!zh_w2.empty() && zh_w2.back() == '\n');
                    while (!zh_w2.empty() && (zh_w2.back() == '\n' || zh_w2.back() == '\r')) zh_w2.pop_back();
                    g_rt.win2_book_para += zh_w2;
                    g_rt.win[2].active = true;
                    g_rt.suppress_printf = true;
                    g_rt.stat_ui_hits++;
                    if (flush_now) flush_book_para();
                    return;
                }
            }
        }

        if (g_rt.win[2].active) {
            if (fmt == "\n" || fmt == "\n\n") {
                flush_book_para();
                /* End of typed keyword/number line: bake input_echo onto last line */
                if (!g_rt.win[2].input_echo.empty()) {
                    bool has_alpha = false;
                    for (unsigned char c : g_rt.win[2].input_echo) {
                        if (std::isalpha(c)) { has_alpha = true; break; }
                    }
                    if (has_alpha) {
                        MarkConvTopicAsked(g_rt.win[2].input_echo);
                        RecordDiscoveredTopic(g_rt.win[2].input_echo, "");
                    }
                    CommitResult cr = ValidateAndLayout({{g_rt.win[2].input_echo, SpanStyle::Prompt}},
                                                        WindowInnerWidth2x(2), measurer);
                    if (cr.committed) {
                        g_rt.win[2].AppendLines(cr.lines, true);
                    }
                    g_rt.win[2].input_echo.clear();
                }
                g_rt.win[2].show_cursor = false;
                g_rt.win2_last_digit_prompt_pc = 0xFFFF;
                g_rt.suppress_printf = true;
                return;
            }
            if (in_conv != 0 && fmt == "%d\n\n") {
                /* OP_GETDIGIT (0xFC) prints CON_printf("%d\n\n", number) after single-digit entry */
                int16_t num = int16_t(mem_readw(sp_pt + 8));
                std::string ns = std::to_string(num);
                CommitResult cr = ValidateAndLayout({{ns, SpanStyle::Prompt}},
                                                    WindowInnerWidth2x(2), measurer);
                if (cr.committed) {
                    g_rt.win[2].AppendLines(cr.lines, g_rt.win[2].show_cursor);
                }
                g_rt.win[2].input_echo.clear();
                g_rt.win[2].show_cursor = false;
                g_rt.win2_last_digit_prompt_pc = 0xFFFF;
                g_rt.suppress_printf = true;
                return;
            }
            if (in_conv != 0 && fmt == "%s\n\n" && !arg0_s.empty()) {
                /* OP_GETCHR (0xFA) prints CON_printf("%s\n\n", TalkInput) */
                CommitResult cr = ValidateAndLayout({{arg0_s, SpanStyle::Prompt}},
                                                    WindowInnerWidth2x(2), measurer);
                if (cr.committed) {
                    g_rt.win[2].AppendLines(cr.lines, g_rt.win[2].show_cursor);
                }
                g_rt.win[2].input_echo.clear();
                g_rt.win[2].show_cursor = false;
                g_rt.win2_last_digit_prompt_pc = 0xFFFF;
                g_rt.suppress_printf = true;
                return;
            }
            if (in_conv != 0 && fmt == "%c") {
                /* OP_GET (0xF8) single-key echo (e.g. Y / N) */
                char ch = char(mem_readw(sp_pt + 8) & 0xFF);
                if (ch >= 0x20 && ch < 0x7F) {
                    std::string cs(1, ch);
                    CommitResult cr = ValidateAndLayout({{cs, SpanStyle::Prompt}},
                                                        WindowInnerWidth2x(2), measurer);
                    if (cr.committed) {
                        if (!g_rt.win[2].lines.empty() && !g_rt.win[2].lines.back().chars.empty()) {
                            g_rt.win[2].AppendLines({StyledLine{}}, false);
                        }
                        g_rt.win[2].AppendLines(cr.lines, false);
                    }
                    g_rt.win[2].show_cursor = false;
                    g_rt.suppress_printf = true;
                    return;
                }
            }
        }
        return;
    }

    /* ---- Window 3: Bottom-right Message Log & Look Combiner ---- */
    if (clip.win_idx == 3) {
        auto commit_log = [&](const std::string &text, SpanStyle st, bool inline_append, bool ends_nl) -> bool {
            std::string clean = text;
            bool force_nl = false;
            while (!clean.empty() && (clean[0] == '\n' || clean[0] == '\r')) {
                force_nl = true;
                clean.erase(clean.begin());
            }
            if (clean.empty()) {
                g_rt.win3_last_ended_nl = ends_nl;
                g_rt.suppress_printf = true;
                return true;
            }
            TokenContext empty_ctx;
            auto runs = ExpandTemplateToRuns(clean, empty_ctx, st);
            int max_w3 = WindowInnerWidth2x(3);
            CommitResult cr = ValidateAndLayout(runs, max_w3, measurer);
            if (!cr.committed) return false;
            g_rt.win[3].AppendLines(cr.lines, inline_append && !force_nl, max_w3);
            g_rt.win3_last_ended_nl = ends_nl;
            g_rt.suppress_printf = true;
            return true;
        };

        auto format_con_printf_zh = [&](const std::string &en_fmt, const std::string &zh_tpl) -> std::string {
            /* Extract ordered medium-model Borland C varargs from guest stack (sp_pt + 8) */
            std::vector<std::string> args;
            uint16_t arg_off = 8;
            for (size_t i = 0; i < en_fmt.size(); ++i) {
                if (en_fmt[i] != '%' || i + 1 >= en_fmt.size()) continue;
                char next = en_fmt[i + 1];
                if (next == '%' || next == '/') { ++i; continue; }
                size_t j = i + 1;
                while (j < en_fmt.size() && ((en_fmt[j] >= '0' && en_fmt[j] <= '9') || en_fmt[j] == '-' || en_fmt[j] == '+')) {
                    ++j;
                }
                if (j >= en_fmt.size()) break;
                char spec = en_fmt[j];
                std::string sub_fmt = en_fmt.substr(i, j - i + 1);
                if (sub_fmt.size() > 8) sub_fmt = std::string("%") + spec;
                uint16_t raw = mem_readw(sp_pt + arg_off);
                arg_off += 2;
                if (spec == 's') {
                    std::string s = raw ? ReadGuestCString(g_rt.dgroup_seg, raw, 64) : std::string();
                    std::string tr = s;
                    if (!s.empty()) {
                        if (!g_rt.pack.LookupObject(-1, s, tr) &&
                            !g_rt.pack.LookupUi(1, s, tr) &&
                            !g_rt.pack.LookupUi(3, s, tr) &&
                            !g_rt.pack.LookupDirection(s, tr)) {
                            tr = s;
                        }
                    }
                    args.push_back(tr);
                } else if (spec == 'd') {
                    char nb[32];
                    snprintf(nb, sizeof(nb), sub_fmt.c_str(), int(int16_t(raw)));
                    args.push_back(nb);
                } else if (spec == 'u') {
                    char nb[32];
                    snprintf(nb, sizeof(nb), sub_fmt.c_str(), unsigned(raw));
                    args.push_back(nb);
                } else if (spec == 'x' || spec == 'X') {
                    char hb[32];
                    snprintf(hb, sizeof(hb), sub_fmt.c_str(), unsigned(raw));
                    args.push_back(hb);
                } else if (spec == 'c') {
                    char ch = char(raw & 0xFF);
                    args.push_back((ch >= 32 && ch < 127) ? std::string(1, ch) : std::string());
                }
                i = j;
            }
            if (args.empty()) return zh_tpl;
            std::string out;
            out.reserve(zh_tpl.size() + 32);
            size_t ai = 0;
            for (size_t i = 0; i < zh_tpl.size(); ++i) {
                if (zh_tpl[i] == '%' && i + 1 < zh_tpl.size()) {
                    char next = zh_tpl[i + 1];
                    if (next == '%') { out.push_back('%'); ++i; continue; }
                    if (next == '/') { out.push_back('/'); ++i; continue; }
                    size_t j = i + 1;
                    while (j < zh_tpl.size() && ((zh_tpl[j] >= '0' && zh_tpl[j] <= '9') || zh_tpl[j] == '-' || zh_tpl[j] == '+')) {
                        ++j;
                    }
                    if (j < zh_tpl.size() && (zh_tpl[j] == 's' || zh_tpl[j] == 'd' || zh_tpl[j] == 'u' ||
                                              zh_tpl[j] == 'x' || zh_tpl[j] == 'X' || zh_tpl[j] == 'c')) {
                        if (ai < args.size()) out += args[ai++];
                        i = j;
                        continue;
                    }
                }
                out.push_back(zh_tpl[i]);
            }
            return out;
        };

        /* Bake any completed Window 3 CON_gets input_echo before committing new text */
        if (!g_rt.win[3].input_echo.empty() &&
            mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) == 0) {
            CommitResult ecr = ValidateAndLayout({{g_rt.win[3].input_echo, SpanStyle::Normal}},
                                                 WindowInnerWidth2x(3), measurer);
            if (ecr.committed) {
                g_rt.win[3].AppendLines(ecr.lines, true, WindowInnerWidth2x(3));
            }
            g_rt.win[3].input_echo.clear();
            g_rt.win[3].show_cursor = false;
        }

        /* Look combiner state machine */
        if (fmt == "You see ") {
            g_rt.look_pending = true;
            g_rt.look_buf = "你看見";
            g_rt.suppress_printf = true;
            return;
        }
        if (g_rt.look_pending) {
            if (fmt == "a " || fmt == "an " || fmt == "the " || fmt == "some ") {
                g_rt.suppress_printf = true;
                return;
            }
            if (fmt == "%d " || fmt == "%u ") {
                /* PrintObjCountOrArticle calls CON_printf("%d ", count) for stackable items */
                uint16_t raw_cnt = mem_readw(sp_pt + 8);
                int cnt = (fmt == "%d ") ? int(int16_t(raw_cnt)) : int(raw_cnt);
                if (!g_rt.look_buf.empty() && g_rt.look_buf.back() != ' ') g_rt.look_buf.push_back(' ');
                g_rt.look_buf += std::to_string(cnt) + " ";
                g_rt.suppress_printf = true;
                return;
            }
            if (fmt == "darkness.\n" || fmt == "darkness.") {
                g_rt.look_buf += "一片漆黑。";
                g_rt.look_pending = false;
                if (commit_log(g_rt.look_buf, SpanStyle::Normal, false, true)) {
                    g_rt.stat_obj_hits++;
                }
                g_rt.look_buf.clear();
                return;
            }
            if (fmt == "yourself.\n" || fmt == "yourself.") {
                g_rt.look_buf += "你自己。";
                g_rt.look_pending = false;
                if (commit_log(g_rt.look_buf, SpanStyle::Normal, false, true)) {
                    g_rt.stat_obj_hits++;
                }
                g_rt.look_buf.clear();
                return;
            }
            if (fmt == "nothing!\n" || fmt == "nothing!" || fmt == "nothing") {
                /* MD CmdLook prints NothingMsg ("nothing!\n") followed by ".\n"; SE prints "nothing" + ".\n" */
                g_rt.look_buf += "空無一物";
                g_rt.suppress_printf = true;
                return;
            }
            if (fmt == ".\n" || fmt == ".\r\n" || fmt == ".") {
                g_rt.look_buf += "。";
                g_rt.look_pending = false;
                if (commit_log(g_rt.look_buf, SpanStyle::Normal, false, true)) {
                    g_rt.stat_obj_hits++;
                }
                g_rt.look_buf.clear();
                return;
            }
            /* Object / tile name printed during Look! */
            std::string obj_zh;
            int oid = g_rt.last_obj_valid ? g_rt.last_obj_num : -1;
            g_rt.last_obj_valid = false;
            if (g_rt.pack.LookupObject(oid, fmt, obj_zh)) {
                g_rt.look_buf += obj_zh;
            } else if (fmt.find('%') != std::string::npos) {
                g_rt.look_buf += format_con_printf_zh(fmt, fmt);
            } else {
                g_rt.look_buf += fmt;
            }
            g_rt.suppress_printf = true;
            return;
        }

        /* Command prompt: "%s%>" or "\n%s%>" */
        if (fmt == "%s%>" || fmt == "\n%s%>") {
            if (g_rt.win[3].active) {
                std::string p_name = arg0_s.empty() ? "聖者" : arg0_s;
                commit_log(p_name + ">", SpanStyle::Normal, false, false);
                g_rt.win[3].show_cursor = true;
            }
            return;
        }

        /* Command verb: "%s-" (Look, Talk, Use, Get, Drop, Move, Rest, Attack) */
        if (fmt == "%s-" && !arg0_s.empty()) {
            std::string zh_cmd;
            if (g_rt.pack.LookupUi(3, "CMD:" + arg0_s, zh_cmd)) {
                commit_log(zh_cmd, SpanStyle::System, true, false);
                g_rt.win[3].show_cursor = false;
                g_rt.stat_ui_hits++;
                return;
            }
            if (g_rt.win[3].active) {
                commit_log(arg0_s + "-", SpanStyle::Normal, true, false);
                return;
            }
        }

        /* Dynamic UI templates & inline articles/conjunctions (Get / SearchObj / Move / Drop) */
        if (fmt == "a " || fmt == "an " || fmt == "the " || fmt == "some ") {
            g_rt.suppress_printf = true;
            return;
        }
        if (fmt == ", ") {
            commit_log("、", SpanStyle::Normal, true, false);
            return;
        }
        if (fmt == " and " || fmt == "and ") {
            commit_log("與", SpanStyle::Normal, true, false);
            return;
        }
        if (fmt == ".\n" || fmt == ".\r\n" || fmt == ".") {
            bool ends_nl = (fmt.size() > 1);
            commit_log("。", SpanStyle::Normal, true, ends_nl);
            return;
        }
        if (fmt == "To ") {
            if (commit_log("往", SpanStyle::Normal, false, false)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "Location: ") {
            if (commit_log("位置：", SpanStyle::Normal, false, false)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "nowhere.\n") {
            if (commit_log("無處。", SpanStyle::Normal, true, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "nobody.\n") {
            if (commit_log("無人。", SpanStyle::Normal, true, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "%s.\n" && !arg0_s.empty()) {
            std::string tr = arg0_s;
            if (g_rt.pack.LookupDirection(arg0_s, tr) ||
                g_rt.pack.LookupObject(-1, arg0_s, tr) ||
                g_rt.pack.LookupUi(1, arg0_s, tr) ||
                g_rt.pack.LookupUi(3, arg0_s, tr)) {
                if (commit_log(tr + "。", SpanStyle::Normal, !g_rt.win3_last_ended_nl, true)) {
                    g_rt.stat_ui_hits++;
                }
                return;
            }
        }
        if (fmt == "%d " || fmt == "%u ") {
            uint16_t raw_cnt = mem_readw(sp_pt + 8);
            int cnt = (fmt == "%d ") ? int(int16_t(raw_cnt)) : int(raw_cnt);
            commit_log(std::to_string(cnt) + " ", SpanStyle::Normal, !g_rt.win3_last_ended_nl, false);
            return;
        }
        if (fmt == "%d\n" || fmt == "%u\n") {
            uint16_t raw_cnt = mem_readw(sp_pt + 8);
            int cnt = (fmt == "%d\n") ? int(int16_t(raw_cnt)) : int(raw_cnt);
            commit_log(std::to_string(cnt), SpanStyle::Normal, !g_rt.win3_last_ended_nl, true);
            g_rt.win[3].show_cursor = false;
            return;
        }
        if (fmt == "0   \n" || fmt == "0\n") {
            commit_log("0", SpanStyle::Normal, !g_rt.win3_last_ended_nl, true);
            g_rt.win[3].show_cursor = false;
            return;
        }
        if (fmt == "Y\n") {
            commit_log("是", SpanStyle::Normal, !g_rt.win3_last_ended_nl, true);
            g_rt.win[3].show_cursor = false;
            return;
        }
        if (fmt == "%s can't be used.\n" && !arg0_s.empty()) {
            std::string obj_zh = arg0_s;
            g_rt.pack.LookupObject(-1, arg0_s, obj_zh);
            if (commit_log(obj_zh + "無法使用。", SpanStyle::Normal, false, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "12:%02d A.M.\n" || fmt == "12:%02d P.M.\n") {
            uint16_t mins = mem_readw(sp_pt + 8);
            bool is_am = (fmt.find("A.M.") != std::string::npos);
            char tb[32];
            snprintf(tb, sizeof(tb), "%s 12:%02u。", is_am ? "凌晨" : "中午", unsigned(mins) % 60u);
            if (commit_log(tb, SpanStyle::Normal, !g_rt.win3_last_ended_nl, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "%d:%02d A.M.\n" || fmt == "%d:%02d P.M.\n") {
            int16_t hrs = int16_t(mem_readw(sp_pt + 8));
            uint16_t mins = mem_readw(sp_pt + 10);
            bool is_am = (fmt.find("A.M.") != std::string::npos);
            char tb[32];
            snprintf(tb, sizeof(tb), "%s %d:%02u。", is_am ? "上午" : "下午", int(hrs), unsigned(mins) % 60u);
            if (commit_log(tb, SpanStyle::Normal, !g_rt.win3_last_ended_nl, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }
        if (fmt == "You hear something to the %s!\n" && !arg0_s.empty()) {
            std::string dir_zh = arg0_s;
            g_rt.pack.LookupDirection(arg0_s, dir_zh);
            if (commit_log("你聽見" + dir_zh + "方傳來動靜！", SpanStyle::Normal, false, true)) {
                g_rt.stat_ui_hits++;
            }
            return;
        }

        /* Direct UI table lookup (supports both exact `ui` and hashed `ui_h` + varargs substitution) */
        std::string zh_ui;
        if (g_rt.pack.LookupUi(3, fmt, zh_ui)) {
            bool starts_nl = (!fmt.empty() && (fmt[0] == '\n' || fmt[0] == '\r')) ||
                             (!zh_ui.empty() && (zh_ui[0] == '\n' || zh_ui[0] == '\r'));
            bool ends_nl = (!fmt.empty() && (fmt.back() == '\n' || fmt.back() == '\r'));
            bool inline_app = (!starts_nl && !g_rt.win3_last_ended_nl) ||
                              (fmt == "Save game? " || fmt == "Pass!\n" || fmt == "what?\n");
            if (fmt.find('%') != std::string::npos) {
                zh_ui = format_con_printf_zh(fmt, zh_ui);
            }
            while (!zh_ui.empty() && (zh_ui.front() == '\n' || zh_ui.front() == '\r')) zh_ui.erase(zh_ui.begin());
            while (!zh_ui.empty() && (zh_ui.back() == '\n' || zh_ui.back() == '\r')) zh_ui.pop_back();
            if (commit_log(zh_ui, SpanStyle::Normal, inline_app, ends_nl)) {
                g_rt.stat_ui_hits++;
                /* Show live blinking cursor on interactive Window 3 input prompts */
                if (fmt == "How many? " || fmt == "sunrise? " || fmt == "sunset? " ||
                    fmt == "N\nHow many hours? " || fmt == "Save game? " ||
                    fmt == "\nDo you really want to sleep anyway? ") {
                    g_rt.win[3].input_echo.clear();
                    g_rt.win[3].show_cursor = true;
                } else {
                    g_rt.win[3].show_cursor = false;
                }
            }
            return;
        }

        /* Single char echo like 'Y' / '1'..'9' after Save game? or How many hours? */
        if (fmt == "%c\n" && g_rt.win[3].active) {
            char ch = char(mem_readw(sp_pt + 8) & 0xFF);
            if (ch >= 32 && ch < 127) {
                commit_log(std::string(1, ch), SpanStyle::Normal, true, true);
                g_rt.win[3].show_cursor = false;
            }
            return;
        }

        /* Bare object or NPC name printed after Talk-/Use-/Get- in Window 3 */
        if (g_rt.win[3].active && fmt != "\n" && !fmt.empty()) {
            bool starts_nl = (fmt[0] == '\n' || fmt[0] == '\r');
            bool ends_nl = (fmt.back() == '\n' || fmt.back() == '\r');
            std::string trimmed = fmt;
            while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) trimmed.pop_back();
            std::string lookup_name = (trimmed == "%s" && !arg0_s.empty()) ? arg0_s : trimmed;
            std::string zh_nm;
            if (g_rt.pack.LookupObject(-1, lookup_name, zh_nm) || g_rt.pack.LookupUi(1, lookup_name, zh_nm)) {
                commit_log(zh_nm, SpanStyle::Normal, !starts_nl && !g_rt.win3_last_ended_nl, ends_nl);
                g_rt.stat_obj_hits++;
                return;
            }
            std::string fb = trimmed;
            if (fb.find('%') != std::string::npos) {
                fb = format_con_printf_zh(fmt, trimmed);
            }
            if (!fb.empty()) {
                commit_log(fb, SpanStyle::Normal, !starts_nl && !g_rt.win3_last_ended_nl, ends_nl);
            } else {
                g_rt.win3_last_ended_nl = ends_nl;
                g_rt.suppress_printf = true;
            }
        }
        return;
    }

    /* ---- Window 1: Tight Per-Span Panel Labels (NEVER covers portraits/slots) ---- */
    if (clip.win_idx == 1) {
        const bool from_stat_seg = (g_rt.stat_seg != 0 && g_rt.printf_ret_cs == g_rt.stat_seg);
        /* When ShowPortrait() (objcmd.c, NOT status.c) draws an NPC portrait nameplate at the
         * bottom of Window 1 (cy == 12), clear any stale party-list / inventory labels above it. */
        if (!from_stat_seg && clip.oy + clip.cy >= 13 && (clip.ox + clip.cx) < 30) {
            g_rt.win[1].panel_labels.clear();
        }
        std::string lookup_key = fmt;
        int cell_w = int(fmt.size());
        if ((fmt == "%s" || fmt == "%s\n") && !arg0_s.empty()) {
            lookup_key = arg0_s;
            cell_w = int(arg0_s.size());
        }
        uint8_t status_disp = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
        /* Only match Party View names when called from status.c (STAT_ShowParty):
         * ShowPortrait() in objcmd.c prints the NPC nameplate at cy==12 BEFORE setting
         * StatusDisplay=0x9e, so checking from_stat_seg prevents false matches on cy==12! */
        bool md_party_name = (from_stat_seg && g_rt.prof.game_id == "md" && status_disp == 0x91 &&
                              (fmt == "%s" || fmt == "%s\n") && (clip.cy % 3 == 0) && !arg0_s.empty());
        bool se_party_name = (from_stat_seg && g_rt.prof.game_id == "se" && status_disp == 0x91 &&
                              (fmt == "%s" || fmt == "%s\n") && (clip.cy % 2 == 1) && !arg0_s.empty());
        bool portrait_plaque = (!from_stat_seg && clip.cy == 12 &&
                                (fmt == "%s" || fmt == "%s\n") && !arg0_s.empty());
        bool panel_title = (from_stat_seg &&
                            (status_disp == 0x90 || status_disp == 0x92) &&
                            (fmt == "%s" || fmt == "%s\n") && clip.cy == 0 && !arg0_s.empty());
        std::string zh_lbl;
        bool matched = g_rt.pack.LookupUi(1, lookup_key, zh_lbl) || g_rt.pack.LookupObject(-1, lookup_key, zh_lbl);
        if (!matched && (md_party_name || se_party_name || portrait_plaque || panel_title)) {
            /* Also render the player's own name (e.g. Pman) cleanly in Party View, Portrait & Inventory */
            zh_lbl = lookup_key;
            matched = true;
        }
        if (matched) {
            int target_w_cells = portrait_plaque ? 14 : (md_party_name ? 8 : (se_party_name ? 9 : (panel_title ? 12 : std::max(cell_w, 4))));
            int max_w_px = target_w_cells * 16;
            CommitResult cr = ValidateAndLayout({{zh_lbl, SpanStyle::Normal}}, max_w_px, measurer);
            if (cr.committed && !cr.lines.empty()) {
                PanelLabelSpan span;
                span.orig_cell_x = clip.ox + clip.cx;
                span.orig_cell_y = clip.oy + clip.cy;
                span.orig_cell_w = std::max(1, cell_w);
                if (portrait_plaque) {
                    /* Conversation / Look NPC Portrait nameplate (objcmd.c ShowPortrait, cy == 12):
                     * keep exact vertical row (oy + 12) and center cleanly inside the 14-cell plaque! */
                    span.cell_x = clip.ox + 1;
                    span.cell_y = clip.oy + 12;
                    span.cell_w = 14;
                    span.center = true;
                } else if (md_party_name) {
                    /* MD Party View: left-aligned beside sprite (col 4..11), SAME row as HP (cy + 1) */
                    span.cell_x = clip.ox + 4;
                    span.cell_y = clip.oy + clip.cy + 1;
                    span.cell_w = 8;
                    span.center = false;
                } else if (se_party_name) {
                    /* SE Party View: left-aligned beside sprite (col 3..12), SAME row as HP (cy - 1) */
                    span.cell_x = clip.ox + 3;
                    span.cell_y = clip.oy + clip.cy - 1;
                    span.cell_w = 9;
                    span.center = false;
                } else if (panel_title) {
                    span.cell_x = clip.ox + 2;
                    span.cell_y = clip.oy + clip.cy;
                    span.cell_w = 12;
                    span.center = true;
                } else {
                    span.cell_x = clip.ox + clip.cx;
                    span.cell_y = clip.oy + clip.cy;
                    span.cell_w = std::max(cell_w, int((cr.lines[0].width_px + 15) / 16));
                    span.center = (clip.attr & 0x02) != 0;
                }
                /* Clamp to window 1 right edge */
                int max_cells = (clip.ox + clip.cols) - span.cell_x;
                if (span.cell_w > max_cells) span.cell_w = max_cells;
                span.bg_pal = clip.bg;
                span.fg_pal = clip.fg;
                span.line = cr.lines[0];
                g_rt.win[1].UpsertPanelLabel(span);
                if (portrait_plaque && mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) {
                    std::string spk = zh_lbl;
                    if (lookup_key == "yourself" || spk == "你自己") {
                        std::string pname = ReadPartyMemberNameZh(0);
                        if (!pname.empty()) spk = pname;
                    }
                    if (!spk.empty()) {
                        if (g_rt.win2_active_speaker.empty()) {
                            g_rt.win2_active_speaker = spk;
                        } else if (g_rt.win2_active_speaker != spk) {
                            g_rt.win2_active_speaker = spk;
                            if (g_rt.win[2].active && !g_rt.win[2].lines.empty()) {
                                g_rt.win2_pending_speaker_tag = spk;
                            }
                        }
                    }
                }
                g_rt.suppress_printf = true;
                g_rt.stat_ui_hits++;
            }
        }
    }
}

/* ============================================================================
 * 6. High-Res Rendering & Alpha Blending (Supports 2x 640x400 & 4x 1280x800)
 * ============================================================================ */

inline void WritePixel32(uint8_t *dst, uint8_t r, uint8_t g, uint8_t b,
                         unsigned int rs, unsigned int gs, unsigned int bs) {
    uint32_t v = (uint32_t(r) << rs) | (uint32_t(g) << gs) | (uint32_t(b) << bs) | 0xFF000000u;
    /* Note: for RGBA8888 (rs=0, gs=8, bs=16), alpha is at bit 24 (0xFF000000).
     * For BGRA (bs=0, gs=8, rs=16), alpha is also at bit 24. */
    std::memcpy(dst, &v, 4);
}

inline void BlendPixel32(uint8_t *dst, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha,
                         unsigned int rs, unsigned int gs, unsigned int bs) {
    if (alpha == 0) return;
    if (alpha == 255) {
        WritePixel32(dst, r, g, b, rs, gs, bs);
        return;
    }
    uint32_t cur = 0;
    std::memcpy(&cur, dst, 4);
    uint8_t dr = uint8_t((cur >> rs) & 0xFFu);
    uint8_t dg = uint8_t((cur >> gs) & 0xFFu);
    uint8_t db = uint8_t((cur >> bs) & 0xFFu);
    uint8_t nr = uint8_t((uint32_t(r) * alpha + uint32_t(dr) * (255u - alpha)) / 255u);
    uint8_t ng = uint8_t((uint32_t(g) * alpha + uint32_t(dg) * (255u - alpha)) / 255u);
    uint8_t nb = uint8_t((uint32_t(b) * alpha + uint32_t(db) * (255u - alpha)) / 255u);
    WritePixel32(dst, nr, ng, nb, rs, gs, bs);
}

void GetPalRgb(const uint8_t *vga_pal_rgba, uint8_t idx, uint8_t &r, uint8_t &g, uint8_t &b) {
    if (!vga_pal_rgba) { r = g = b = 0; return; }
    r = vga_pal_rgba[size_t(idx) * 4 + 0];
    g = vga_pal_rgba[size_t(idx) * 4 + 1];
    b = vga_pal_rgba[size_t(idx) * 4 + 2];
}

void FillRect32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                int x0, int y0, int w, int h,
                uint8_t r, uint8_t g, uint8_t b,
                unsigned int rs, unsigned int gs, unsigned int bs) {
    int x1 = std::min<int>(int(out_w), x0 + w);
    int y1 = std::min<int>(int(out_h), y0 + h);
    x0 = std::max<int>(0, x0);
    y0 = std::max<int>(0, y0);
    for (int y = y0; y < y1; ++y) {
        uint8_t *row = out_base + size_t(y) * out_pitch;
        for (int x = x0; x < x1; ++x) {
            WritePixel32(row + size_t(x) * 4, r, g, b, rs, gs, bs);
        }
    }
}

void DrawVintageGoldLines32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                            int rx0, int ry0, int rw, int rh,
                            int scale_factor,
                            const std::vector<std::string> &lines,
                            float fade,
                            unsigned int rs, unsigned int gs, unsigned int bs) {
    if (lines.empty() || fade <= 0.01f) return;
    FreeTypeFontCache &fc = g_rt.title_font.IsReady() ? g_rt.title_font : g_rt.font;
    if (!fc.IsReady()) return;

    const bool faux_bold = !fc.IsVfBold();
    int font_px = std::max(14, 9 * scale_factor + scale_factor / 2); /* ~19px@2x, 38px@4x */
    auto measure_line = [&](const std::string &s, int px) -> int {
        std::vector<uint32_t> cps;
        if (!DecodeUtf8Strict(s, cps)) return 0;
        int w = 0;
        for (uint32_t cp : cps) {
            const CachedGlyph &g = fc.GetGlyph(px, cp);
            if (g.valid) w += g.advance_px;
        }
        return w;
    };
    /* Auto-shrink font size slightly if any line exceeds box width */
    const int max_line_w = std::max(24, rw - 2 * scale_factor);
    while (font_px > 12) {
        int widest = 0;
        for (const auto &s : lines) widest = std::max(widest, measure_line(s, font_px));
        if (widest <= max_line_w) break;
        font_px -= std::max(1, scale_factor / 2);
    }

    int line_h = int(font_px * 1.32);
    int total_h = int(lines.size()) * line_h;
    int start_y = ry0 + (rh - total_h) / 2;
    int baseline_ofs = (font_px * 4) / 5;
    int sh_dx = std::max(1, scale_factor / 2);
    int sh_dy = std::max(1, scale_factor / 2);
    uint8_t sh_r = uint8_t(std::min(255.0f, 68.0f * fade));
    uint8_t sh_g = uint8_t(std::min(255.0f, 40.0f * fade));
    uint8_t sh_b = uint8_t(std::min(255.0f, 6.0f * fade));

    for (size_t li = 0; li < lines.size(); ++li) {
        std::vector<uint32_t> cps;
        if (!DecodeUtf8Strict(lines[li], cps)) continue;
        int lw = measure_line(lines[li], font_px);
        int pen_x = rx0 + (rw - lw) / 2;
        int baseline_y = start_y + int(li) * line_h + baseline_ofs;
        for (uint32_t cp : cps) {
            const CachedGlyph &g = fc.GetGlyph(font_px, cp);
            if (!g.valid) continue;
            int gx0 = pen_x + g.left;
            int gy0 = baseline_y - g.top;
            /* 1. Crisp 3D dark-umber drop shadow */
            for (int row = 0; row < g.height; ++row) {
                int sy = gy0 + row + sh_dy;
                if (sy < 0 || sy >= int(out_h)) continue;
                uint8_t *dst_row = out_base + size_t(sy) * out_pitch;
                const uint8_t *src = g.alpha.data() + size_t(row) * size_t(g.width);
                for (int col = 0; col < g.width; ++col) {
                    uint8_t a = src[col];
                    if (a == 0) continue;
                    int sx = gx0 + col + sh_dx;
                    if (sx >= 0 && sx < int(out_w)) {
                        BlendPixel32(dst_row + size_t(sx) * 4, sh_r, sh_g, sh_b, a, rs, gs, bs);
                    }
                }
            }
            /* 2. Warm antique-gold vertical gradient matching original Victorian intertitles */
            int denom = std::max(1, g.height - 1);
            for (int row = 0; row < g.height; ++row) {
                int sy = gy0 + row;
                if (sy < 0 || sy >= int(out_h)) continue;
                float t = float(row) / float(denom);
                float rf, gf, bf;
                if (t < 0.5f) {
                    float u = t * 2.0f;
                    rf = 248.0f + (228.0f - 248.0f) * u;
                    gf = 226.0f + (178.0f - 226.0f) * u;
                    bf = 122.0f + (64.0f - 122.0f) * u;
                } else {
                    float u = (t - 0.5f) * 2.0f;
                    rf = 228.0f + (176.0f - 228.0f) * u;
                    gf = 178.0f + (114.0f - 178.0f) * u;
                    bf = 64.0f + (24.0f - 64.0f) * u;
                }
                uint8_t cr = uint8_t(std::min(255.0f, rf * fade));
                uint8_t cg = uint8_t(std::min(255.0f, gf * fade));
                uint8_t cb = uint8_t(std::min(255.0f, bf * fade));
                uint8_t *dst_row = out_base + size_t(sy) * out_pitch;
                const uint8_t *src = g.alpha.data() + size_t(row) * size_t(g.width);
                for (int col = 0; col < g.width; ++col) {
                    uint8_t a = src[col];
                    if (a == 0) continue;
                    int sx = gx0 + col;
                    if (sx >= 0 && sx < int(out_w)) {
                        BlendPixel32(dst_row + size_t(sx) * 4, cr, cg, cb, a, rs, gs, bs);
                    }
                    if (faux_bold && sx + 1 >= 0 && sx + 1 < int(out_w)) {
                        BlendPixel32(dst_row + size_t(sx + 1) * 4, cr, cg, cb, uint8_t((uint32_t(a) * 165u) / 255u), rs, gs, bs);
                    }
                }
            }
            pen_x += g.advance_px;
        }
    }
}

void DrawStyledLine32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                      int pen_x, int baseline_y, int line_top_y, int line_h_px,
                      int clip_x1, int clip_y0, int clip_y1,
                      int font_px_size,
                      const StyledLine &line,
                      const WindowOverlay &win,
                      const uint8_t *vga_pal_rgba,
                      unsigned int rs, unsigned int gs, unsigned int bs,
                      const std::string &extra_utf8 = "",
                      bool draw_cursor = false,
                      bool collect_hotspots = false) {
    uint8_t fg_r = 0, fg_g = 0, fg_b = 0;
    uint8_t kw_r = 180, kw_g = 24, kw_b = 24;
    uint8_t pr_r = 20, pr_g = 40, pr_b = 180;
    GetPalRgb(vga_pal_rgba, win.fg_pal, fg_r, fg_g, fg_b);
    GetPalRgb(vga_pal_rgba, win.red_pal, kw_r, kw_g, kw_b);
    if (win.prompt_pal != win.fg_pal) {
        GetPalRgb(vga_pal_rgba, win.prompt_pal, pr_r, pr_g, pr_b);
    }

    auto blit_cp = [&](uint32_t cp, SpanStyle st) {
        const CachedGlyph &g = g_rt.font.GetGlyph(font_px_size, cp);
        if (!g.valid) return;
        uint8_t r = fg_r, gr = fg_g, b = fg_b;
        if (st == SpanStyle::Keyword) { r = kw_r; gr = kw_g; b = kw_b; }
        else if (st == SpanStyle::Prompt) { r = pr_r; gr = pr_g; b = pr_b; }

        int gx0 = pen_x + g.left;
        int gy0 = baseline_y - g.top;
        for (int row = 0; row < g.height; ++row) {
            int dy = gy0 + row;
            if (dy < clip_y0 || dy >= clip_y1 || dy < 0 || dy >= int(out_h)) continue;
            uint8_t *dst_row = out_base + size_t(dy) * out_pitch;
            const uint8_t *src_row = g.alpha.data() + size_t(row) * size_t(g.width);
            for (int col = 0; col < g.width; ++col) {
                int dx = gx0 + col;
                if (dx < 0 || dx >= clip_x1 || dx >= int(out_w)) continue;
                uint8_t a = src_row[col];
                if (a > 0) {
                    BlendPixel32(dst_row + size_t(dx) * 4, r, gr, b, a, rs, gs, bs);
                }
            }
        }
        pen_x += g.advance_px;
    };

    uint16_t cur_kw = 0;
    int kw_x0 = 0;
    auto flush_kw_hotspot = [&](int kw_x1) {
        if (!collect_hotspots || cur_kw == 0 || cur_kw > line.keywords.size() || kw_x1 <= kw_x0) return;
        const std::string &en_kw = line.keywords[cur_kw - 1];
        if (en_kw.empty()) return;
        RuntimeState::ClickHotspot hs{kw_x0, line_top_y, kw_x1, line_top_y + line_h_px, en_kw, false};
        g_rt.win2_hotspots.push_back(hs);
        /* Draw subtle underline on hover so clickable red keywords feel responsive */
        if (g_rt.mouse_surf_x >= hs.x0 && g_rt.mouse_surf_x < hs.x1 &&
            g_rt.mouse_surf_y >= hs.y0 && g_rt.mouse_surf_y < hs.y1) {
            FillRect32(out_base, out_w, out_h, out_pitch,
                       hs.x0, std::min(clip_y1 - 2, baseline_y + 2),
                       hs.x1 - hs.x0, std::max(1, line_h_px / 14),
                       kw_r, kw_g, kw_b, rs, gs, bs);
        }
    };

    for (const auto &sc : line.chars) {
        if (pen_x >= clip_x1) break;
        if (collect_hotspots && sc.kw_idx != cur_kw) {
            flush_kw_hotspot(pen_x);
            cur_kw = sc.kw_idx;
            kw_x0 = pen_x;
        }
        blit_cp(sc.cp, sc.style);
    }
    if (collect_hotspots && cur_kw != 0) {
        flush_kw_hotspot(pen_x);
    }

    if (!extra_utf8.empty()) {
        std::vector<uint32_t> ecps;
        if (DecodeUtf8Strict(extra_utf8, ecps)) {
            for (uint32_t cp : ecps) {
                if (pen_x >= clip_x1) break;
                if (cp >= 0x20u) blit_cp(cp, SpanStyle::Prompt);
            }
        }
    }
    if (draw_cursor && pen_x + 4 < clip_x1) {
        int cur_w = std::max(2, font_px_size / 2);
        int cur_h = std::max(4, font_px_size - 2);
        FillRect32(out_base, out_w, out_h, out_pitch,
                   pen_x + 1, baseline_y - cur_h + 2, cur_w, cur_h,
                   pr_r, pr_g, pr_b, rs, gs, bs);
    }
}

/* Forward declaration for DrawWin2ChoiceBar32 */
void DrawUtf8TextCentered32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int cx0, int cy0, int cw, int ch,
    int font_px, const char *utf8,
    uint8_t fg_r, uint8_t fg_g, uint8_t fg_b,
    unsigned int rs, unsigned int gs, unsigned int bs);

/* Detect active TalkDriver input opcode right before Talk_PC (0xF7=ASKTOP, 0xF8=GET,
 * 0xF9=GETSTR, 0xFA=GETCHR, 0xFB=GETINT, 0xFC=GETDIGIT). Returns 0 if none. */
uint8_t DetectActiveTalkInputOp() {
    if (g_rt.is_launcher || !g_rt.win[2].active || g_rt.dgroup_seg == 0) return 0;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0) return 0;
    uint16_t tpc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
    if (tpc == 0 || tpc >= 16384) return 0;
    uint16_t tb_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf));
    uint16_t tb_seg = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf + 2));
    if (tb_seg == 0) return 0;
    uint8_t op = mem_readb(PhysMake(tb_seg, uint16_t(tb_off + tpc - 1)));
    if (op >= 0xF7 && op <= 0xFC) return op;
    return 0;
}

/* Detect active 0xF8 (ASKC single-key choice like "yn") in TalkBuf near Talk_PC */
std::string DetectActiveAskChoices() {
    if (g_rt.is_launcher || !g_rt.win[2].active) return {};
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0) return {};
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0) return {};
    uint16_t tpc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
    if (tpc == 0 || tpc >= 16384) return {};
    uint16_t tb_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf));
    uint16_t tb_seg = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_TalkBuf + 2));
    if (tb_seg == 0) return {};
    PhysPt base = PhysMake(tb_seg, tb_off);
    int scan_back = std::min<int>(int(tpc), 14);
    for (int back = 0; back <= scan_back; ++back) {
        uint8_t b = mem_readb(base + PhysPt(tpc - back));
        if (b == 0xF8) {
            std::string choices;
            for (int k = 1; k <= 10; ++k) {
                uint8_t ch = mem_readb(base + PhysPt(tpc - back + k));
                if (ch >= 0x21 && ch < 0x7F) choices.push_back(char(ch));
                else break;
            }
            if (!choices.empty() && int(choices.size()) + 1 >= back - 1) {
                return choices;
            }
            return {};
        }
        if (back > 0 && b >= 0x80) break; /* Hit another opcode before finding 0xF8 */
    }
    return {};
}

/* Draw sleek bottom Quick-Keyword Bar / ASKC Choice Bar / Pause Bar inside Window 2 */
void DrawWin2ChoiceBar32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                         int rx0, int bar_y0, int rw, int bar_h,
                         int scale_factor,
                         const WindowOverlay &win,
                         const uint8_t *vga_pal_rgba,
                         unsigned int rs, unsigned int gs, unsigned int bs,
                         const std::vector<std::pair<std::string, std::string>> &buttons,
                         bool single_key_no_enter) {
    if (buttons.empty()) return;
    uint8_t bg_r = 160, bg_g = 148, bg_b = 112;
    uint8_t fg_r = 0, fg_g = 0, fg_b = 0;
    GetPalRgb(vga_pal_rgba, win.bg_pal, bg_r, bg_g, bg_b);
    GetPalRgb(vga_pal_rgba, win.fg_pal, fg_r, fg_g, fg_b);

    uint8_t sep_r = uint8_t(std::max(0, int(bg_r) - 48));
    uint8_t sep_g = uint8_t(std::max(0, int(bg_g) - 44));
    uint8_t sep_b = uint8_t(std::max(0, int(bg_b) - 36));
    FillRect32(out_base, out_w, out_h, out_pitch, rx0 + scale_factor, bar_y0, rw - 2 * scale_factor, std::max(1, scale_factor / 2),
               sep_r, sep_g, sep_b, rs, gs, bs);

    int n = int(buttons.size());
    int chip_font_px = std::max(11, 5 * scale_factor + scale_factor / 2);
    int gap = std::max(2, scale_factor + 1);
    int inner_w = rw - 2 * scale_factor;
    int chip_w = (inner_w - gap * (n - 1)) / n;
    int chip_y0 = bar_y0 + scale_factor;
    int chip_h = std::max(12, bar_h - scale_factor - 1);

    for (int i = 0; i < n; ++i) {
        int cx0 = rx0 + scale_factor + i * (chip_w + gap);
        int cx1 = cx0 + chip_w;
        int cy1 = chip_y0 + chip_h;
        int nav_idx = int(g_rt.win2_nav_items.size());
        bool focused = (g_rt.win2_focus_idx == nav_idx);
        bool hover = focused || (g_rt.mouse_surf_x >= cx0 && g_rt.mouse_surf_x < cx1 &&
                                 g_rt.mouse_surf_y >= chip_y0 && g_rt.mouse_surf_y < cy1);

        uint8_t pill_r = hover ? uint8_t(std::min(255, int(bg_r) + (focused ? 52 : 34))) : uint8_t(std::max(0, int(bg_r) - 18));
        uint8_t pill_g = hover ? uint8_t(std::min(255, int(bg_g) + (focused ? 44 : 30))) : uint8_t(std::max(0, int(bg_g) - 18));
        uint8_t pill_b = hover ? uint8_t(std::min(255, int(bg_b) + (focused ? 24 : 22))) : uint8_t(std::max(0, int(bg_b) - 14));
        FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, chip_w, chip_h,
                   pill_r, pill_g, pill_b, rs, gs, bs);
        if (focused) {
            int ft = std::max(2, scale_factor / 2);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, chip_w, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy1 - ft, chip_w, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx1 - ft, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
        } else {
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, chip_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy1 - 1, chip_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
        }

        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, chip_w, chip_h,
                               chip_font_px, buttons[size_t(i)].first.c_str(), fg_r, fg_g, fg_b, rs, gs, bs);

        RuntimeState::ClickHotspot hs{cx0, chip_y0, cx1, cy1, buttons[size_t(i)].second, true, single_key_no_enter, 0};
        g_rt.win2_hotspots.push_back(hs);
        g_rt.win2_nav_items.push_back(hs);
    }
}

/* Draw Unified Smart Dialogue Bar inside Window 2:
 * integrates discovered clues, basic commands (姓名/職業), contextual 是/否, and right-pinned 再見. */
void DrawTopicClueBar32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                        int rx0, int bar_y0, int rw, int bar_h,
                        int scale_factor,
                        const WindowOverlay &win,
                        const uint8_t *vga_pal_rgba,
                        unsigned int rs, unsigned int gs, unsigned int bs,
                        const std::vector<MatchedTopicPill> &pills,
                        bool pin_bye,
                        bool has_clues) {
    if (pills.empty() && !pin_bye) return;
    uint8_t bg_r = 160, bg_g = 148, bg_b = 112;
    uint8_t fg_r = 0, fg_g = 0, fg_b = 0;
    uint8_t kw_r = 168, kw_g = 24, kw_b = 24;
    GetPalRgb(vga_pal_rgba, win.bg_pal, bg_r, bg_g, bg_b);
    GetPalRgb(vga_pal_rgba, win.fg_pal, fg_r, fg_g, fg_b);
    GetPalRgb(vga_pal_rgba, win.red_pal, kw_r, kw_g, kw_b);

    uint8_t sep_r = uint8_t(std::max(0, int(bg_r) - 48));
    uint8_t sep_g = uint8_t(std::max(0, int(bg_g) - 44));
    uint8_t sep_b = uint8_t(std::max(0, int(bg_b) - 36));
    FillRect32(out_base, out_w, out_h, out_pitch, rx0 + scale_factor, bar_y0,
               rw - 2 * scale_factor, std::max(1, scale_factor / 2),
               sep_r, sep_g, sep_b, rs, gs, bs);

    int chip_font_px = std::max(11, 5 * scale_factor + scale_factor / 2);
    int gap = std::max(2, scale_factor + 1);
    int chip_y0 = bar_y0 + scale_factor + std::max(1, scale_factor / 2);
    int chip_h = std::max(12, bar_h - 2 * scale_factor - 1);
    int pad_x = std::max(3, 2 * scale_factor);

    auto measure_utf8_w = [&](const std::string &s) -> int {
        std::vector<uint32_t> cps;
        if (!DecodeUtf8Strict(s, cps)) return 0;
        int tw = 0;
        for (uint32_t cp : cps) tw += g_rt.font.GetGlyph(chip_font_px, cp).advance_px;
        return tw;
    };

    /* Left mode badge ("線索" or "話題"), only shown when clues are present */
    int pills_x0 = rx0 + scale_factor;
    if (has_clues) {
        const char *tag_lbl = (g_rt.topic_bar_mode == RuntimeState::TopicBarMode::AllNpc) ? "話題" : "線索";
        int tag_w = measure_utf8_w(tag_lbl) + pad_x * 2;
        int tag_x0 = rx0 + scale_factor;
        FillRect32(out_base, out_w, out_h, out_pitch, tag_x0, chip_y0, tag_w, chip_h,
                   uint8_t(std::max(0, int(bg_r) - 42)),
                   uint8_t(std::max(0, int(bg_g) - 42)),
                   uint8_t(std::max(0, int(bg_b) - 36)), rs, gs, bs);
        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, tag_x0, chip_y0, tag_w, chip_h,
                               chip_font_px, tag_lbl, fg_r, fg_g, fg_b, rs, gs, bs);
        pills_x0 = tag_x0 + tag_w + gap;
    }

    /* Reserve right-pinned [再見] layout first, but draw it AFTER pills so win2_nav_items stays left-to-right */
    int r_edge = rx0 + rw - scale_factor;
    int right_limit = r_edge;
    int bye_w = 0, bye_x0 = 0, bye_x1 = 0, bye_y1 = chip_y0 + chip_h;
    if (pin_bye) {
        bye_w = std::max(chip_font_px * 2 + pad_x, measure_utf8_w("再見") + pad_x * 2);
        bye_x0 = r_edge - bye_w;
        bye_x1 = r_edge;
        right_limit = bye_x0 - gap;
    }

    auto draw_pin_bye = [&]() {
        if (!pin_bye) return;
        int nav_idx = int(g_rt.win2_nav_items.size());
        bool focused = (g_rt.win2_focus_idx == nav_idx);
        bool hov = focused || (g_rt.mouse_surf_x >= bye_x0 && g_rt.mouse_surf_x < bye_x1 &&
                               g_rt.mouse_surf_y >= chip_y0 && g_rt.mouse_surf_y < bye_y1);
        FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, bye_w, chip_h,
                   hov ? uint8_t(std::min(255, int(bg_r) + (focused ? 52 : 36))) : uint8_t(std::max(0, int(bg_r) - 20)),
                   hov ? uint8_t(std::min(255, int(bg_g) + (focused ? 44 : 32))) : uint8_t(std::max(0, int(bg_g) - 20)),
                   hov ? uint8_t(std::min(255, int(bg_b) + (focused ? 24 : 24))) : uint8_t(std::max(0, int(bg_b) - 16)),
                   rs, gs, bs);
        if (focused) {
            int ft = std::max(2, scale_factor / 2);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, bye_w, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, bye_y1 - ft, bye_w, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x1 - ft, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
        } else {
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, bye_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, bye_y1 - 1, bye_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, 1, chip_h, sep_r, sep_g, sep_b, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bye_x1 - 1, chip_y0, 1, chip_h, sep_r, sep_g, sep_b, rs, gs, bs);
        }
        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, bye_x0, chip_y0, bye_w, chip_h,
                               chip_font_px, "再見", fg_r, fg_g, fg_b, rs, gs, bs);
        RuntimeState::ClickHotspot hs{bye_x0, chip_y0, bye_x1, bye_y1, "bye", true, false, 0};
        g_rt.win2_hotspots.push_back(hs);
        g_rt.win2_nav_items.push_back(hs);
    };

    if (pills.empty()) {
        g_rt.topic_bar_total_pages = 1;
        g_rt.topic_bar_page = 0;
        draw_pin_bye();
        return;
    }

    /* Pack scrollable pills into pages that fit horizontally inside remaining width */
    int nav_btn_w = chip_font_px + pad_x;
    int full_avail_w = right_limit - pills_x0;
    if (full_avail_w < 20) {
        draw_pin_bye();
        return;
    }

    auto pack_pages = [&](int avail_w) {
        std::vector<std::vector<size_t>> pages;
        std::vector<size_t> cur;
        int used_w = 0;
        for (size_t i = 0; i < pills.size(); ++i) {
            int pw = std::max(chip_font_px * 2, measure_utf8_w(pills[i].label_zh) + pad_x * 2);
            if (pw > avail_w) pw = avail_w;
            int need = cur.empty() ? pw : (gap + pw);
            if (!cur.empty() && used_w + need > avail_w) {
                pages.push_back(std::move(cur));
                cur.clear();
                used_w = 0;
                need = pw;
            }
            cur.push_back(i);
            used_w += need;
        }
        if (!cur.empty()) pages.push_back(std::move(cur));
        return pages;
    };

    auto pages = pack_pages(full_avail_w);
    bool need_nav = (pages.size() > 1);
    if (need_nav) {
        int nav_reserve = nav_btn_w * 2 + gap * 2;
        if (full_avail_w > nav_reserve + 24) {
            pages = pack_pages(full_avail_w - nav_reserve);
        }
    }
    int total_pages = std::max(1, int(pages.size()));
    g_rt.topic_bar_total_pages = total_pages;
    if (g_rt.topic_bar_page < 0) g_rt.topic_bar_page = 0;
    if (g_rt.topic_bar_page >= total_pages) g_rt.topic_bar_page = total_pages - 1;

    int pen_x = pills_x0;
    int max_pill_x1 = need_nav ? (right_limit - nav_btn_w * 2 - gap * 2) : right_limit;
    for (size_t idx : pages[size_t(g_rt.topic_bar_page)]) {
        const auto &tp = pills[idx];
        int pw = std::max(chip_font_px * 2, measure_utf8_w(tp.label_zh) + pad_x * 2);
        if (pen_x + pw > max_pill_x1) pw = std::max(12, max_pill_x1 - pen_x);
        int cx0 = pen_x;
        int cx1 = cx0 + pw;
        int cy1 = chip_y0 + chip_h;
        int nav_idx = int(g_rt.win2_nav_items.size());
        bool focused = (g_rt.win2_focus_idx == nav_idx);
        bool hover = focused || (g_rt.mouse_surf_x >= cx0 && g_rt.mouse_surf_x < cx1 &&
                                 g_rt.mouse_surf_y >= chip_y0 && g_rt.mouse_surf_y < cy1);

        bool red_accent = (!tp.is_basic && !tp.asked);
        uint8_t pr = hover ? uint8_t(std::min(255, int(bg_r) + (focused ? 54 : 42)))
                           : (tp.asked ? uint8_t(std::max(0, int(bg_r) - 26))
                                       : (red_accent ? uint8_t(std::min(255, int(bg_r) + 18))
                                                     : uint8_t(std::max(0, int(bg_r) - 16))));
        uint8_t pg = hover ? uint8_t(std::min(255, int(bg_g) + (focused ? 46 : 36)))
                           : (tp.asked ? uint8_t(std::max(0, int(bg_g) - 24))
                                       : (red_accent ? uint8_t(std::min(255, int(bg_g) + 14))
                                                     : uint8_t(std::max(0, int(bg_g) - 16))));
        uint8_t pb = hover ? uint8_t(std::min(255, int(bg_b) + (focused ? 24 : 26)))
                           : (tp.asked ? uint8_t(std::max(0, int(bg_b) - 20))
                                       : (red_accent ? uint8_t(std::min(255, int(bg_b) + 8))
                                                     : uint8_t(std::max(0, int(bg_b) - 12))));
        FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, pw, chip_h, pr, pg, pb, rs, gs, bs);

        if (focused) {
            int ft = std::max(2, scale_factor / 2);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, pw, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy1 - ft, pw, ft, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx1 - ft, chip_y0, ft, chip_h, 212, 52, 24, rs, gs, bs);
        } else {
            uint8_t br = red_accent ? kw_r : sep_r;
            uint8_t bgc = red_accent ? kw_g : sep_g;
            uint8_t bb = red_accent ? kw_b : sep_b;
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, pw, 1, br, bgc, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy1 - 1, pw, 1, br, bgc, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, 1, chip_h, br, bgc, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, cx1 - 1, chip_y0, 1, chip_h, br, bgc, bb, rs, gs, bs);
        }

        uint8_t tr = tp.asked ? uint8_t(std::min(255, int(fg_r) + 68)) : (red_accent ? kw_r : fg_r);
        uint8_t tg = tp.asked ? uint8_t(std::min(255, int(fg_g) + 60)) : (red_accent ? kw_g : fg_g);
        uint8_t tb = tp.asked ? uint8_t(std::min(255, int(fg_b) + 48)) : (red_accent ? kw_b : fg_b);
        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, cx0, chip_y0, pw, chip_h,
                               chip_font_px, tp.label_zh.c_str(), tr, tg, tb, rs, gs, bs);

        RuntimeState::ClickHotspot hs{cx0, chip_y0, cx1, cy1, tp.send_en, true, false, 0};
        g_rt.win2_hotspots.push_back(hs);
        g_rt.win2_nav_items.push_back(hs);
        pen_x = cx1 + gap;
    }

    if (need_nav) {
        int nx1 = right_limit - nav_btn_w;
        int nx0 = nx1 - gap - nav_btn_w;
        auto draw_nav = [&](int bx0, const char *sym, int delta) {
            int bx1 = bx0 + nav_btn_w;
            int by1 = chip_y0 + chip_h;
            bool hov = (g_rt.mouse_surf_x >= bx0 && g_rt.mouse_surf_x < bx1 &&
                        g_rt.mouse_surf_y >= chip_y0 && g_rt.mouse_surf_y < by1);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, chip_y0, nav_btn_w, chip_h,
                       hov ? uint8_t(std::min(255, int(bg_r) + 34)) : uint8_t(std::max(0, int(bg_r) - 24)),
                       hov ? uint8_t(std::min(255, int(bg_g) + 30)) : uint8_t(std::max(0, int(bg_g) - 22)),
                       hov ? uint8_t(std::min(255, int(bg_b) + 22)) : uint8_t(std::max(0, int(bg_b) - 18)),
                       rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, chip_y0, nav_btn_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by1 - 1, nav_btn_w, 1, sep_r, sep_g, sep_b, rs, gs, bs);
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, bx0, chip_y0, nav_btn_w, chip_h,
                                   chip_font_px, sym, fg_r, fg_g, fg_b, rs, gs, bs);
            g_rt.win2_hotspots.push_back({bx0, chip_y0, bx1, by1, "", true, false, delta});
        };
        draw_nav(nx0, "←", -1);
        draw_nav(nx1, "→", +1);
    }
    draw_pin_bye();
}

/* Preserve software VGA mouse cursor pixels on top of any active overlay rect */
void RestoreMouseCursorOverRect32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int rx0, int ry0, int rx1, int ry1,
    uint8_t bg_pal,
    const uint8_t *vga_src, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!vga_src || !vga_pal_rgba || vga_w < 320 || vga_h < 200) return;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) == 0) return;

    int16_t mx = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Mouse + 2)));
    int16_t my = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Mouse + 4)));

    uint8_t bg_r = 0, bg_g = 0, bg_b = 0;
    GetPalRgb(vga_pal_rgba, bg_pal, bg_r, bg_g, bg_b);
    const bool is_32bpp = (vga_pitch >= vga_w * 4);
    const bool is_16bpp = (!is_32bpp && vga_pitch >= vga_w * 2);

    double sx = double(out_w) / 320.0;
    double sy = double(out_h) / 200.0;
    double vga_sx = double(vga_w) / 320.0;
    double vga_sy = double(vga_h) / 200.0;

    int vrx0 = std::max(0, int(std::floor(rx0 / sx)));
    int vry0 = std::max(0, int(std::floor(ry0 / sy)));
    int vrx1 = std::min(320, int(std::ceil(rx1 / sx)));
    int vry1 = std::min(200, int(std::ceil(ry1 / sy)));

    int lx0 = std::max(0, int(mx) - 8);
    int ly0 = std::max(0, int(my) - 8);
    int lx1 = std::min(320, int(mx) + 14);
    int ly1 = std::min(200, int(my) + 14);

    for (int ly = ly0; ly < ly1; ++ly) {
        int vy = std::min<int>(int(vga_h) - 1, int(ly * vga_sy));
        const uint8_t *vrow = vga_src + size_t(vy) * vga_pitch;
        int dy0 = int(ly * sy);
        int dy1 = std::min<int>(int(out_h), int((ly + 1) * sy));
        if (dy1 <= ry0 || dy0 >= ry1) continue;
        for (int lx = lx0; lx < lx1; ++lx) {
            int vx = std::min<int>(int(vga_w) - 1, int(lx * vga_sx));
            uint8_t r = 0, g = 0, b = 0;
            if (is_32bpp) {
                const uint8_t *p = vrow + size_t(vx) * 4;
                b = p[0]; g = p[1]; r = p[2]; /* DOSBox-X 32bpp cache is B,G,R,0 */
            } else if (is_16bpp) {
                continue; /* Unsupported intermediate 16bpp cache */
            } else {
                uint8_t idx = vrow[vx];
                if (idx == bg_pal) continue;
                GetPalRgb(vga_pal_rgba, idx, r, g, b);
            }
            if (std::abs(int(r) - int(bg_r)) <= 4 &&
                std::abs(int(g) - int(bg_g)) <= 4 &&
                std::abs(int(b) - int(bg_b)) <= 4) {
                continue;
            }
            /* Filter out stray dark underlying VGA text pixels (e.g. CMND/RANGE bitmap text):
             * a near-black pixel belongs to the mouse cursor's 1px outline ONLY if an immediate
             * 8-neighbor is a genuine cursor body pixel. For neighbors outside the overlay rect
             * (e.g. button bevels/borders), require bright cursor colors so dull UI borders
             * never trigger false positives along the rect edge. */
            if (r < 28 && g < 28 && b < 28) {
                bool touches_cursor_body = false;
                for (int ny = std::max(0, ly - 1); ny <= std::min(199, ly + 1) && !touches_cursor_body; ++ny) {
                    int nvy = std::min<int>(int(vga_h) - 1, int(ny * vga_sy));
                    const uint8_t *nvrow = vga_src + size_t(nvy) * vga_pitch;
                    for (int nx = std::max(0, lx - 1); nx <= std::min(319, lx + 1); ++nx) {
                        if (nx == lx && ny == ly) continue;
                        int nvx = std::min<int>(int(vga_w) - 1, int(nx * vga_sx));
                        uint8_t nr = 0, ng = 0, nb = 0;
                        if (is_32bpp) {
                            const uint8_t *np = nvrow + size_t(nvx) * 4;
                            nb = np[0]; ng = np[1]; nr = np[2];
                        } else if (!is_16bpp) {
                            uint8_t nidx = nvrow[nvx];
                            if (nidx == bg_pal) continue;
                            GetPalRgb(vga_pal_rgba, nidx, nr, ng, nb);
                        } else {
                            continue;
                        }
                        bool is_bg = (std::abs(int(nr) - int(bg_r)) <= 6 &&
                                      std::abs(int(ng) - int(bg_g)) <= 6 &&
                                      std::abs(int(nb) - int(bg_b)) <= 6);
                        bool is_dark = (nr < 28 && ng < 28 && nb < 28);
                        bool inside_rect = (nx >= vrx0 && nx < vrx1 && ny >= vry0 && ny < vry1);
                        if (!is_bg && !is_dark) {
                            if (inside_rect || std::max<int>(nr, std::max<int>(ng, nb)) >= 185 || nb >= 130) {
                                touches_cursor_body = true;
                                break;
                            }
                        }
                    }
                }
                if (!touches_cursor_body) continue;
            }
            int dx0 = int(lx * sx);
            int dx1 = std::min<int>(int(out_w), int((lx + 1) * sx));
            if (dx1 <= rx0 || dx0 >= rx1) continue;
            for (int dy = std::max(dy0, ry0); dy < std::min(dy1, ry1); ++dy) {
                uint8_t *orow = out_base + size_t(dy) * out_pitch;
                for (int dx = std::max(dx0, rx0); dx < std::min(dx1, rx1); ++dx) {
                    WritePixel32(orow + size_t(dx) * 4, r, g, b, rs, gs, bs);
                }
            }
        }
    }
}

/* Optional P5 High-Res HUD Label Overlays for image-embedded controls:
 * - MD: Replaces vertical English letters on the 8 bottom brass levers with crisp
 *   high-res vertical zh-TW labels (palette-fade-safe via live brass pixel sampling)
 *   + hover tooltip with shortcut key.
 * - SE: Adds sleek micro-labels along the bottom lip of the 9 stone command icons
 *   + hover tooltip with shortcut key.
 * Controlled by WOU_ZH_HUD_LABELS (default 1; set 0 to keep raw original graphics). */
void SampleVgaRgbAtVirtual(
    const uint8_t *vga_src, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba, int vx_320, int vy_200,
    uint8_t &out_r, uint8_t &out_g, uint8_t &out_b) {
    out_r = out_g = out_b = 0;
    if (!vga_src || vga_w < 320 || vga_h < 200) return;
    int px = std::max(0, std::min<int>(int(vga_w) - 1, int((vx_320 * double(vga_w)) / 320.0)));
    int py = std::max(0, std::min<int>(int(vga_h) - 1, int((vy_200 * double(vga_h)) / 200.0)));
    const uint8_t *row = vga_src + size_t(py) * vga_pitch;
    if (vga_pitch >= vga_w * 4) {
        const uint8_t *p = row + size_t(px) * 4;
        out_b = p[0]; out_g = p[1]; out_r = p[2];
    } else if (vga_pitch < vga_w * 2 && vga_pal_rgba) {
        GetPalRgb(vga_pal_rgba, row[px], out_r, out_g, out_b);
    }
}

void DrawUtf8TextCentered32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int cx0, int cy0, int cw, int ch,
    int font_px, const char *utf8,
    uint8_t fg_r, uint8_t fg_g, uint8_t fg_b,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    std::vector<uint32_t> cps;
    if (!DecodeUtf8Strict(utf8, cps) || cps.empty()) return;
    int total_w = 0;
    for (uint32_t cp : cps) total_w += g_rt.font.GetGlyph(font_px, cp).advance_px;
    int pen_x = cx0 + std::max(0, (cw - total_w) / 2);
    int base_y = cy0 + int(ch * 0.78);
    int cx1 = cx0 + cw;
    int cy1 = cy0 + ch;
    for (uint32_t cp : cps) {
        const CachedGlyph &g = g_rt.font.GetGlyph(font_px, cp);
        if (!g.valid) continue;
        int gx0 = pen_x + g.left;
        int gy0 = base_y - g.top;
        for (int r = 0; r < g.height; ++r) {
            int dy = gy0 + r;
            if (dy < cy0 || dy >= cy1 || dy < 0 || dy >= int(out_h)) continue;
            uint8_t *dst_row = out_base + size_t(dy) * out_pitch;
            const uint8_t *src_row = g.alpha.data() + size_t(r) * size_t(g.width);
            for (int c = 0; c < g.width; ++c) {
                int dx = gx0 + c;
                if (dx < cx0 || dx >= cx1 || dx < 0 || dx >= int(out_w)) continue;
                if (src_row[c] > 0) {
                    BlendPixel32(dst_row + size_t(dx) * 4, fg_r, fg_g, fg_b, src_row[c], rs, gs, bs);
                }
            }
        }
        pen_x += g.advance_px;
    }
}

void DrawHudTooltipPill32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int anchor_cx, int anchor_y0, int scale_factor,
    const char *tooltip_utf8,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    int tip_font_px = std::max(11, 6 * scale_factor);
    std::vector<uint32_t> cps;
    if (!DecodeUtf8Strict(tooltip_utf8, cps) || cps.empty()) return;
    int tw = 0;
    for (uint32_t cp : cps) tw += g_rt.font.GetGlyph(tip_font_px, cp).advance_px;
    int pad_x = 4 * scale_factor;
    int pill_w = tw + pad_x * 2;
    int pill_h = tip_font_px + 3 * scale_factor;
    int px0 = std::max(2, std::min<int>(int(out_w) - pill_w - 2, anchor_cx - pill_w / 2));
    int py0 = std::max(2, anchor_y0 - pill_h - 2 * scale_factor);

    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pill_w, pill_h, 36, 28, 18, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pill_w, 1, 212, 178, 92, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0 + pill_h - 1, pill_w, 1, 212, 178, 92, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, 1, pill_h, 212, 178, 92, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, px0 + pill_w - 1, py0, 1, pill_h, 212, 178, 92, rs, gs, bs);
    DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, px0, py0, pill_w, pill_h,
                           tip_font_px, tooltip_utf8, 250, 240, 200, rs, gs, bs);
}

void DrawHudLabelsOverlay32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_rt.hud_labels_enabled || g_rt.is_launcher) return;

    if (g_rt.prof.game_id == "md") {
        /* Guard against screen fades / title screens: check 3 widely separated brass plate points
         * so a 16x16 software mouse cursor hovering over one lever can never hide all 8 labels. */
        uint8_t br = 0, bg = 0, bb = 0;
        bool brass_ok = false;
        static const int kMdProbeX[3] = {17, 89, 143};
        for (int px : kMdProbeX) {
            uint8_t r = 0, g = 0, b = 0;
            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, px, 194, r, g, b);
            if (r > 150 && g > 110 && b < 115) {
                br = r; bg = g; bb = b;
                brass_ok = true;
                break;
            }
        }
        if (!brass_ok) return;

        struct MdLeverDef { const char *c1; const char *c2; const char *tip; };
        static const MdLeverDef kMdLevers[8] = {
            {"攻", "擊", "攻擊 (A)"},
            {"交", "談", "交談 (T)"},
            {"察", "看", "察看 (L)"},
            {"拾", "取", "拾取 (G)"},
            {"丟", "棄", "丟棄 (D)"},
            {"移", "動", "移動 (M)"},
            {"使", "用", "使用 (U)"},
            {"戰", "鬥", "戰鬥模式 (B)"},
        };

        int vfont_px = std::max(10, 5 * scale_factor + scale_factor / 2); /* 11px@2x, 22px@4x */
        int hovered = -1;
        for (int i = 0; i < 8; ++i) {
            int vx0 = 16 + i * 18;
            int rx0 = int(vx0 * sx);
            int ry0 = int(165 * sy);
            int rw = std::max(8, int(6 * sx));   /* covers x=[vx0..vx0+5], never clips lever knob */
            int rh = std::max(24, int(30 * sy)); /* covers y=[165..195] */

            uint8_t pr = br, pg = bg, pb = bb;
            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx0 + 1, 194, pr, pg, pb);
            if (!(pr > 140 && pg > 100 && pb < 120)) {
                pr = br; pg = bg; pb = bb;
            }
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, pr, pg, pb, rs, gs, bs);

            int cell_h = rh / 2;
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                   rx0, ry0 + scale_factor, rw, cell_h,
                                   vfont_px, kMdLevers[i].c1, 20, 14, 6, rs, gs, bs);
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                   rx0, ry0 + cell_h - scale_factor, rw, cell_h,
                                   vfont_px, kMdLevers[i].c2, 20, 14, 6, rs, gs, bs);

            int full_x0 = int(vx0 * sx);
            int full_x1 = int((vx0 + 17) * sx);
            int full_y0 = int(164 * sy);
            int full_y1 = int(196 * sy);
            if (g_rt.mouse_surf_x >= full_x0 && g_rt.mouse_surf_x < full_x1 &&
                g_rt.mouse_surf_y >= full_y0 && g_rt.mouse_surf_y < full_y1) {
                hovered = i;
            }
        }
            if (hovered >= 0) {
                int anchor_cx = int((16 + hovered * 18 + 8) * sx);
                int anchor_y0 = int(164 * sy);
                DrawHudTooltipPill32(out_base, out_w, out_h, out_pitch, anchor_cx, anchor_y0,
                                     scale_factor, kMdLevers[hovered].tip, rs, gs, bs);
            }
            /* Re-composite the guest software mouse cursor (magnifying glass / crosshair / arrow)
             * on top of our MD lever labels via connected-component flood from cursor body pixels
             * so the cursor is never occluded while underlying English letters stay hidden. */
            if (vga_src_8bpp && vga_pal_rgba && vga_w >= 320 && vga_h >= 200 &&
                mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) != 0) {
                int16_t mx = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Mouse + 2)));
                int16_t my = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Mouse + 4)));
                if (my >= 150 && mx < 176) {
                    const int gw = 24, gh = 24;
                    int gx0 = std::max(0, int(mx) - 8);
                    int gy0 = std::max(0, int(my) - 8);
                    uint8_t pix_r[24 * 24], pix_g[24 * 24], pix_b[24 * 24];
                    uint8_t mark[24 * 24];
                    std::memset(mark, 0, sizeof(mark));
                    int qx[24 * 24], qy[24 * 24], qh = 0, qt = 0;
                    for (int dy = 0; dy < gh; ++dy) {
                        int vy = gy0 + dy;
                        for (int dx = 0; dx < gw; ++dx) {
                            int vx = gx0 + dx;
                            uint8_t r = 0, g = 0, b = 0;
                            if (vx < 320 && vy < 200) {
                                SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, r, g, b);
                            }
                            int idx = dy * gw + dx;
                            pix_r[idx] = r; pix_g[idx] = g; pix_b[idx] = b;
                            /* Cursor body pixels (cyan/blue-white magnifying lens, bright highlight):
                             * never present on warm golden brass plate or dark brown English letters */
                            if (b > 120 || (r > 205 && g > 205 && b > 170)) {
                                mark[idx] = 1;
                                qx[qt] = dx; qy[qt] = dy; qt++;
                            }
                        }
                    }
                    /* Phase 1: 8-connected BFS strictly across non-black cursor body/shading pixels
                     * (NEVER chain through black pixels, or the flood leaks into underlying English letters!). */
                    while (qh < qt) {
                        int cx = qx[qh], cy = qy[qh]; qh++;
                        for (int ny = std::max(0, cy - 1); ny <= std::min(gh - 1, cy + 1); ++ny) {
                            for (int nx = std::max(0, cx - 1); nx <= std::min(gw - 1, cx + 1); ++nx) {
                                int nidx = ny * gw + nx;
                                if (mark[nidx]) continue;
                                uint8_t r = pix_r[nidx], g = pix_g[nidx], b = pix_b[nidx];
                                if (std::abs(int(r) - int(b)) <= 18 && b >= 80 && r <= 235) {
                                    mark[nidx] = 1;
                                    qx[qt] = nx; qy[qt] = ny; qt++;
                                }
                            }
                        }
                    }
                    /* Phase 2: Single-pass 1px black outline dilation around cursor body pixels only. */
                    for (int dy = 0; dy < gh; ++dy) {
                        for (int dx = 0; dx < gw; ++dx) {
                            int idx = dy * gw + dx;
                            if (mark[idx] != 0) continue;
                            uint8_t r = pix_r[idx], g = pix_g[idx], b = pix_b[idx];
                            if (!(r < 32 && g < 32 && b < 32)) continue;
                            bool adj_body = false;
                            for (int ny = std::max(0, dy - 1); ny <= std::min(gh - 1, dy + 1) && !adj_body; ++ny) {
                                for (int nx = std::max(0, dx - 1); nx <= std::min(gw - 1, dx + 1); ++nx) {
                                    if (mark[ny * gw + nx] == 1) {
                                        adj_body = true;
                                        break;
                                    }
                                }
                            }
                            if (adj_body) mark[idx] = 2;
                        }
                    }
                    /* Phase 3: Re-composite cursor pixels strictly over the 6px Chinese label strips. */
                    for (int dy = 0; dy < gh; ++dy) {
                        for (int dx = 0; dx < gw; ++dx) {
                            int idx = dy * gw + dx;
                            if (mark[idx] == 0) continue;
                            int vx = gx0 + dx, vy = gy0 + dy;
                            if (vx < 16 || vx >= 160 || ((vx - 16) % 18) >= 6) continue;
                            if (vy < 165 || vy >= 195) continue;
                            int dx0 = int(vx * sx);
                            int dx1 = int((vx + 1) * sx);
                            int dy0 = int(vy * sy);
                            int dy1 = int((vy + 1) * sy);
                            if (dx0 < dx1 && dy0 < dy1) {
                                FillRect32(out_base, out_w, out_h, out_pitch,
                                           dx0, dy0, dx1 - dx0, dy1 - dy0,
                                           pix_r[idx], pix_g[idx], pix_b[idx], rs, gs, bs);
                            }
                        }
                    }
                }
            }
    } else if (g_rt.prof.game_id == "se") {
        /* Guard against black/faded screens: check 3 widely separated stone UI border points
         * so the software mouse cursor can never occlude the probe and hide SE HUD labels. */
        bool stone_ok = false;
        static const int kSeProbeX[3] = {8, 80, 152};
        for (int px : kSeProbeX) {
            uint8_t sr = 0, sg = 0, sb = 0;
            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, px, 178, sr, sg, sb);
            if (int(sr) + int(sg) + int(sb) >= 80) {
                stone_ok = true;
                break;
            }
        }
        if (!stone_ok) return;

        struct SeIconDef { const char *short_lbl; const char *tip; };
        static const SeIconDef kSeIcons[9] = {
            {"移動", "移動 (M)"},
            {"拾取", "拾取 (G)"},
            {"丟棄", "丟棄 (D)"},
            {"使用", "使用 (U)"},
            {"交談", "交談 (T)"},
            {"察看", "察看 (L)"},
            {"攻擊", "攻擊 (A)"},
            {"休息", "休息 (R)"},
            {"戰鬥", "戰鬥模式 (B)"},
        };

        int micro_px = std::max(8, 4 * scale_factor); /* 8px@2x, 16px@4x */
        int hovered = -1;
        for (int i = 0; i < 9; ++i) {
            int vx0 = 8 + i * 18;
            int rx0 = int(vx0 * sx);
            int rw = std::max(14, int(17 * sx));
            int pill_h = micro_px + scale_factor + 1;
            int ry0 = int(197 * sy) - pill_h;

            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, pill_h, 52, 42, 28, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, 1, 148, 128, 92, rs, gs, bs);
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                   rx0, ry0, rw, pill_h,
                                   micro_px, kSeIcons[i].short_lbl, 244, 232, 196, rs, gs, bs);

            int full_y0 = int(177 * sy);
            int full_y1 = int(197 * sy);
            if (g_rt.mouse_surf_x >= rx0 && g_rt.mouse_surf_x < rx0 + rw &&
                g_rt.mouse_surf_y >= full_y0 && g_rt.mouse_surf_y < full_y1) {
                hovered = i;
            }
        }
        if (hovered >= 0) {
            int anchor_cx = int((8 + hovered * 18 + 8) * sx);
            int anchor_y0 = int(177 * sy);
            DrawHudTooltipPill32(out_base, out_w, out_h, out_pitch, anchor_cx, anchor_y0,
                                 scale_factor, kSeIcons[hovered].tip, rs, gs, bs);
        }
    }
}

/* Forward declarations for Section 8/9/10 overlays */
void FillRectAlpha32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                     int x0, int y0, int w, int h,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t alpha,
                     unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_TickAndDrawU7Mouse32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_DrawPartyStatusHud32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_TickAndDrawCombatHud32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_DrawHoverTooltip32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_TickAndDrawContextAndContainer32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs);

void OpenContainerModal(int16_t container_obj, bool is_map_container);

void WOU_ZH_TickAndDrawEscMenu32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_TickGamepad();
void WOU_ZH_DrawGamepadHudBar32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs);

void WOU_ZH_TickCheats(void) {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return;
    if (g_rt.prof.ds_PartySize == 0) return;
    uint8_t party_sz = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize));
    if (party_sz == 0 || party_sz > 16) return;

    /* 1. Official Alt+2xx debug keys (+ SE Triolo 'cheat' menu): TalkFlags[1] bit 0x40 */
    if (g_rt.prof.ds_TalkFlags != 0) {
        PhysPt tf1 = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TalkFlags + 1));
        uint8_t v = mem_readb(tf1);
        if (g_rt.cheat_debug_keys) {
            if ((v & 0x40) == 0) mem_writeb(tf1, uint8_t(v | 0x40));
        } else if (g_rt.cheat_debug_keys_explicit_off) {
            if ((v & 0x40) != 0) mem_writeb(tf1, uint8_t(v & ~0x40));
        }
    }

    /* 2. Walk-through-walls / No-clip: SpeakGargish (SE) / AvatarNotSolid (MD) */
    if (g_rt.prof.ds_AvatarNotSolid != 0) {
        PhysPt ns_pt = PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_AvatarNotSolid);
        if (g_rt.cheat_noclip) {
            if (mem_readw(ns_pt) == 0) mem_writew(ns_pt, 1);
        } else if (g_rt.cheat_noclip_explicit_off && !g_rt.cheat_noclip_reset_done) {
            /* Clear once on start if turned OFF in settings (without fighting manual Alt+222) */
            if (mem_readw(ns_pt) != 0) mem_writew(ns_pt, 0);
            g_rt.cheat_noclip_reset_done = true;
        }
    }

    /* 3. Party God Mode: keep living party members at MaxHP and free of poison/paralysis */
    if (g_rt.cheat_god_mode && g_rt.prof.ds_HitPoints != 0 &&
        g_rt.prof.ds_STREN != 0 && g_rt.prof.ds_Level != 0) {
        uint16_t lvl_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Level));
        uint16_t lvl_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Level + 2)));
        bool is_md = (g_rt.prof.game_id == "md");

        auto compute_max_hp = [&](uint8_t npc) -> uint8_t {
            if (is_md && npc == 6) return 240;
            int str_val = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc))));
            int lvl_val = (lvl_seg != 0) ? int(mem_readb(PhysMake(lvl_seg, uint16_t(lvl_off + npc)))) : 1;
            int hp = is_md ? (str_val * 2 + lvl_val * 24) : (str_val * 2 + lvl_val * 4);
            if (hp < 1) hp = 1;
            if (hp > 255) hp = 255;
            return uint8_t(hp);
        };

        auto heal_npc = [&](uint8_t npc, uint8_t target_hp) {
            PhysPt st_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc));
            uint8_t st = mem_readb(st_pt);
            if (st & 0x10) return; /* dead */
            if (st & 0x0A) mem_writeb(st_pt, uint8_t(st & ~0x0A)); /* clear poisoned(0x08) & paralysed(0x02) */
            PhysPt hp_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc));
            if (mem_readb(hp_pt) < target_hp) mem_writeb(hp_pt, target_hp);
        };

        for (uint8_t i = 0; i < party_sz; ++i) {
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
            heal_npc(npc, compute_max_hp(npc));
        }
        /* MD Dream World: NPC 0 is the dreamer (uses Avatar NPC 1's MaxHP) */
        if (is_md && g_rt.prof.ds_GameFlags != 0) {
            uint32_t gflags = mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags));
            if (gflags & 0x10u) {
                heal_npc(0, compute_max_hp(1));
            }
        }
    }
}

void CompositeAllOverlays32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    unsigned int rs, unsigned int gs, unsigned int bs,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba) {
    if (!g_wou_zh_hooks_active || !g_rt.font.IsReady() || !out_base || out_w < 640 || out_h < 400) {
        return;
    }

    if (!g_rt.is_launcher) {
        UpdateAutomapFogFromGuest();
    }

    /* Live conversation end check: clear Window 2 when IsInConversation drops to 0 AND CurClip left Window 2
     * (keeps final "Press any key..." prompt and MD book reading visible while Window 2 is still active). */
    if (!g_rt.is_launcher && g_rt.win[2].active) {
        uint8_t in_conv = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation));
        if (in_conv == 0 && ReadCurrentClip().win_idx != 2) {
            g_rt.win[2].Clear();
            g_rt.suppress_win2_script = false;
            g_rt.active_run_start = g_rt.active_run_end = 0xFFFF;
            SaveJournal();
        }
    }

    g_rt.last_out_w = int(out_w);
    g_rt.last_out_h = int(out_h);
    WOU_ZH_TickGamepad();
    g_rt.win2_hotspots.clear();

    double sx = double(out_w) / 320.0;
    double sy = double(out_h) / 200.0;
    int scale_factor = std::max(2, int((out_h + 100) / 200));
    int font_px = 7 * scale_factor; /* 14px @ 640x400 (2x), 28px @ 1280x800 (4x) */
    int line_h_px = 8 * scale_factor; /* 16px @ 2x, 32px @ 4x */
    int baseline_ofs = int(line_h_px * 0.80);

    if (g_rt.is_launcher) {
        g_rt.se_menu_visible = false;
        g_rt.se_menu_count = 0;
        /* MD Intro Victorian Golden Intertitle Cards (CREDITS.LZC[0..5], fade-synced with VGA palette) */
        if (g_rt.prof.game_id == "md" && g_rt.md_credit_card >= 0 && g_rt.md_credit_card < 6 &&
            vga_src_8bpp && vga_w >= 320 && vga_h >= 200) {
            struct MdCreditCardSpec {
                int ex0, ey0, ex1, ey1; /* English ink sample box */
                int bx0, by0, bx1, by1; /* Pure-black cover & zh-TW render box (clear of sepia photo) */
                int gap_x;              /* Pure-black vertical gap column between text and sepia photo */
                const char *l1;
                const char *l2;
                const char *l3;
            };
            static const MdCreditCardSpec kCards[6] = {
                { 31, 62, 167, 135,  14, 54, 174, 144, 174, "在 1893 年哥倫布博覽會，", "天文學家珀西瓦爾·羅威爾", "公開了他的「太空巨砲」" },
                { 46, 77, 172, 131,  20, 56, 180, 148, 180, "在當代最偉大的智者面前，", "他提出了一項", "「火星探索計畫」" },
                {139, 89, 276,  98, 132, 64, 298, 128, 132, "然而，災難突然降臨！", nullptr, nullptr },
                { 55, 77, 138, 119,  14, 60, 146, 140, 146, "太空巨砲竟然", "提前一天發射了！", nullptr },
                {167, 74, 283, 128, 160, 60, 308, 140, 160, "而維多利亞時代的", "各界領袖全都在艙內！", nullptr },
                {181, 76, 299, 131, 169, 62, 314, 144, 169, "如今，必須由你", "前往這顆紅色星球", "將他們平安救回！" },
            };
            const auto &cs = kCards[g_rt.md_credit_card];
            /* Two-phase dissolve-aware detector (0ms delay on entry, 0 English flash on exit):
             * MARTIAN.EXE reveals CREDITS.LZC[0..5] via a 256-color sweep (0x0cb7:0x0001) that paints
             * gold text colors (pal 220/218) BEFORE black margins (pal 0).
             * - Phase 1 (md_credit_shown == true, holding from LoadLzc("credits.lzc") until next LoadLzc):
             *   activate on the VERY FIRST frame any gold text or black margin appears (0ms delay!).
             * - Phase 2 (md_credit_shown == false, after next scene LoadLzc):
             *   stay on only while the old credit card margins & gold ink are still dissolving out. */
            auto sample_max = [&](int vx, int vy) -> int {
                uint8_t r = 0, g = 0, b = 0;
                SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, r, g, b);
                return std::max<int>(r, std::max<int>(g, b));
            };
            static const int kMarginX[6] = {20, 80, 140, 200, 260, 300};
            int margin_black = 0;
            for (int i = 0; i < 6; ++i) {
                if (sample_max(kMarginX[i], 6) < 20) margin_black++;
                if (sample_max(kMarginX[i], 194) < 20) margin_black++;
            }
            int gap_black = 0;
            static const int kGapY[4] = {65, 85, 110, 130};
            for (int i = 0; i < 4; ++i) {
                if (sample_max(cs.gap_x, kGapY[i]) < 20) gap_black++;
            }
            int gold_peak = 0;
            int gold_cnt = 0;
            for (int vy = cs.ey0; vy <= cs.ey1; vy += 2) {
                for (int vx = cs.ex0; vx <= cs.ex1; vx += 2) {
                    uint8_t pr = 0, pg = 0, pb = 0;
                    SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                    if (pr >= 10 && pr >= pg && pg >= pb && (int(pr) - int(pb)) >= 6) {
                        gold_cnt++;
                        if (int(pr) > gold_peak) gold_peak = int(pr);
                    }
                }
            }
            bool show_card = false;
            float fade = 1.0f;
            if (g_rt.md_credit_shown) {
                /* Active holding phase: trigger immediately as soon as card begins revealing! */
                if (gold_cnt >= 1 || margin_black >= 1) {
                    show_card = true;
                    fade = (gold_peak >= 10) ? std::min(1.0f, float(gold_peak) / 215.0f)
                                             : std::min(1.0f, float(margin_black) / 6.0f);
                    if (fade < 0.25f) fade = 0.25f;
                }
            } else {
                /* Exit transition phase (next scene loading/dissolving over card) */
                if (margin_black >= 6 && gap_black >= 2 && gold_cnt >= 6 && gold_peak >= 10) {
                    show_card = true;
                    fade = std::min(1.0f, float(gold_peak) / 215.0f);
                }
            }
            if (show_card) {
                int rx0 = int(cs.bx0 * sx);
                int ry0 = int(cs.by0 * sy);
                int rx1 = int(cs.bx1 * sx);
                int ry1 = int(cs.by1 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rx1 - rx0, ry1 - ry0, 0, 0, 0, rs, gs, bs);
                std::vector<std::string> lines;
                if (cs.l1) lines.emplace_back(cs.l1);
                if (cs.l2) lines.emplace_back(cs.l2);
                if (cs.l3) lines.emplace_back(cs.l3);
                DrawVintageGoldLines32(out_base, out_w, out_h, out_pitch,
                                       rx0, ry0, rx1 - rx0, ry1 - ry0,
                                       scale_factor, lines, fade, rs, gs, bs);
            }
            return;
        }
        if (g_rt.launcher_captions.empty()) {
            /* Optional SE Title Screen Main Menu Traditional Chinese Overlay (clickable + hoverable) */
            if (g_rt.hud_labels_enabled && g_rt.prof.game_id == "se" &&
                vga_src_8bpp && vga_w >= 320 && vga_h >= 200) {
                static const int kRowY0[4] = {116, 133, 150, 167};
                static const int kRowY1[4] = {131, 148, 165, 183};
                int yel_cnt[4] = {0, 0, 0, 0};
                int brn_cnt[4] = {0, 0, 0, 0};
                for (int i = 0; i < 4; ++i) {
                    for (int vy = kRowY0[i]; vy < kRowY1[i]; vy += 2) {
                        for (int vx = 86; vx < 256; vx += 2) {
                            uint8_t pr = 0, pg = 0, pb = 0;
                            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                            if (pr > 215 && pg > 205 && pb < 145) yel_cnt[i]++;
                            else if (pr > 135 && pg > 55 && pg < 130 && pb < 50) brn_cnt[i]++;
                        }
                    }
                }
                int sel_idx = -1;
                int yel_rows = 0;
                int brn_rows = 0;
                for (int i = 0; i < 4; ++i) {
                    if (yel_cnt[i] >= 30) { yel_rows++; sel_idx = i; }
                    else if (brn_cnt[i] >= 35) { brn_rows++; }
                }
                if (yel_rows == 1 && brn_rows >= 2 && sel_idx >= 0) {
                    /* Original SAVAGE.EXE sets menuLast=2 (omits row 3 "Journey Onward") before any
                     * character exists. Detect whether row 3 is actually drawn on VGA so we never
                     * display or click a non-existent 4th option (fixes Issue #2 menu highlight loop). */
                    bool has_row3 = (yel_cnt[3] >= 30 || brn_cnt[3] >= 35);
                    int menu_count = has_row3 ? 4 : 3;
                    int px0 = int(80 * sx);
                    int py0 = int(113 * sy);
                    int px1 = int(266 * sx);
                    int py1 = int((has_row3 ? 186 : 169) * sy);
                    int pw = px1 - px0;
                    int ph = py1 - py0;
                    /* Rich opaque dark-jungle backdrop so zero English ghosting bleeds through */
                    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 16, 22, 14, rs, gs, bs);
                    /* Warm bronze border */
                    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, scale_factor, 186, 138, 62, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px0, py1 - scale_factor, pw, scale_factor, 186, 138, 62, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, scale_factor, ph, 186, 138, 62, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px1 - scale_factor, py0, scale_factor, ph, 186, 138, 62, rs, gs, bs);

                    static const char *kSeMenuLabels[4] = {
                        "前情提要……",
                        "建立新角色",
                        "關於《洪荒帝國》",
                        "繼續冒險",
                    };
                    static const char *kSeMenuSelLabels[4] = {
                        "「 前情提要…… 」",
                        "「 建立新角色 」",
                        "「 關於《洪荒帝國》 」",
                        "「 繼續冒險 」",
                    };
                    int mfont_px = std::max(14, 8 * scale_factor); /* 16px@2x, 32px@4x */
                    g_rt.se_menu_visible = true;
                    g_rt.se_menu_count = menu_count;
                    g_rt.se_menu_sel = sel_idx;
                    g_rt.se_menu_x0 = px0;
                    g_rt.se_menu_x1 = px1;
                    /* Observed-move stepping for mouse-clicked menu target (never overshoots slow redraws,
                     * retries after ~350ms if SAVAGE.EXE FlushKeyboard drops a key, and strictly bounded
                     * by se_menu_count & se_menu_steps_left so it can never loop indefinitely). */
                    if (g_rt.se_menu_target >= 0) {
                        if (g_rt.se_menu_target >= menu_count) {
                            g_rt.se_menu_target = -1;
                            g_rt.se_menu_last_sent_sel = -1;
                            g_rt.se_menu_step_cooldown = 0;
                            g_rt.se_menu_steps_left = 0;
                        } else if (sel_idx == g_rt.se_menu_target) {
                            BIOS_AddKeyToBuffer(0x1C0D); /* Enter */
                            g_rt.se_menu_target = -1;
                            g_rt.se_menu_last_sent_sel = -1;
                            g_rt.se_menu_step_cooldown = 0;
                            g_rt.se_menu_steps_left = 0;
                        } else if (g_rt.se_menu_last_sent_sel == sel_idx && g_rt.se_menu_step_cooldown > 0) {
                            g_rt.se_menu_step_cooldown--;
                        } else if (g_rt.se_menu_steps_left <= 0) {
                            g_rt.se_menu_target = -1;
                            g_rt.se_menu_last_sent_sel = -1;
                            g_rt.se_menu_step_cooldown = 0;
                        } else {
                            BIOS_AddKeyToBuffer((g_rt.se_menu_target > sel_idx) ? 0x5000 /* Down */ : 0x4800 /* Up */);
                            g_rt.se_menu_last_sent_sel = sel_idx;
                            g_rt.se_menu_step_cooldown = 25;
                            g_rt.se_menu_steps_left--;
                        }
                    }
                    for (int i = 0; i < 4; ++i) {
                        if (i >= menu_count) {
                            g_rt.se_menu_ry0[i] = 0;
                            g_rt.se_menu_ry1[i] = 0;
                            continue;
                        }
                        int ry0_m = int(kRowY0[i] * sy);
                        int rh_m = int((kRowY1[i] - kRowY0[i] + 1) * sy);
                        g_rt.se_menu_ry0[i] = ry0_m;
                        g_rt.se_menu_ry1[i] = ry0_m + rh_m;
                        bool is_sel = (i == sel_idx);
                        bool is_hov = (g_rt.mouse_surf_x >= px0 && g_rt.mouse_surf_x < px1 &&
                                       g_rt.mouse_surf_y >= ry0_m && g_rt.mouse_surf_y < ry0_m + rh_m);
                        if (is_sel) {
                            FillRect32(out_base, out_w, out_h, out_pitch,
                                       px0 + 2 * scale_factor, ry0_m, pw - 4 * scale_factor, rh_m,
                                       68, 54, 22, rs, gs, bs);
                        } else if (is_hov) {
                            FillRect32(out_base, out_w, out_h, out_pitch,
                                       px0 + 2 * scale_factor, ry0_m, pw - 4 * scale_factor, rh_m,
                                       38, 42, 24, rs, gs, bs);
                        }
                        const char *lbl = (is_sel || is_hov) ? kSeMenuSelLabels[i] : kSeMenuLabels[i];
                        uint8_t tr = is_sel ? 255 : (is_hov ? 252 : 228);
                        uint8_t tg = is_sel ? 242 : (is_hov ? 220 : 182);
                        uint8_t tb = is_sel ? 112 : (is_hov ? 136 : 102);
                        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                               px0 + 2 * scale_factor, ry0_m, pw - 4 * scale_factor, rh_m,
                                               mfont_px, lbl, tr, tg, tb, rs, gs, bs);
                    }
                }
            } else if (g_rt.hud_labels_enabled && g_rt.prof.game_id == "md" && g_rt.md_menu_active &&
                       vga_src_8bpp && vga_w >= 320 && vga_h >= 200) {
                /* MD Title Screen Main Menu Traditional Chinese Overlay (clickable + hoverable).
                 * Preserves 100% of the ornate Victorian filigree brackets & horizontal rules from MDMENU.LZC! */
                static const int kMdRowBy[4] = {130, 147, 164, 181};
                uint8_t bg_r = 0, bg_g = 0, bg_b = 0;
                SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, 4, 150, bg_r, bg_g, bg_b);
                int logo_peak = 0;
                for (int vy = 32; vy <= 96; vy += 8) {
                    for (int vx = 80; vx <= 240; vx += 8) {
                        uint8_t pr = 0, pg = 0, pb = 0;
                        SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                        int m = std::max(int(pr), std::max(int(pg), int(pb)));
                        if (m > logo_peak) logo_peak = m;
                    }
                }
                if (logo_peak >= 16) {
                    int fil_cnt[4] = {0, 0, 0, 0};
                    for (int i = 0; i < 4; ++i) {
                        int by = kMdRowBy[i];
                        for (int vy = by + 2; vy <= by + 15; vy += 2) {
                            for (int vx = 26; vx <= 53; vx += 2) {
                                uint8_t pr = 0, pg = 0, pb = 0;
                                SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                                int diff = std::abs(int(pr) - int(bg_r)) + std::abs(int(pg) - int(bg_g)) + std::abs(int(pb) - int(bg_b));
                                if (diff >= 18) fil_cnt[i]++;
                            }
                            for (int vx = 264; vx <= 291; vx += 2) {
                                uint8_t pr = 0, pg = 0, pb = 0;
                                SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                                int diff = std::abs(int(pr) - int(bg_r)) + std::abs(int(pg) - int(bg_g)) + std::abs(int(pb) - int(bg_b));
                                if (diff >= 18) fil_cnt[i]++;
                            }
                        }
                    }
                    int sel_idx = -1;
                    int best_cnt = 0;
                    int other_active = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (fil_cnt[i] > best_cnt) {
                            best_cnt = fil_cnt[i];
                            sel_idx = i;
                        }
                    }
                    for (int i = 0; i < 4; ++i) {
                        if (i != sel_idx && fil_cnt[i] > 6) other_active++;
                    }
                    bool has_bracket = (sel_idx >= 0 && best_cnt >= 10 && other_active == 0);
                    bool in_fadein_preview = (best_cnt < 10 && other_active == 0);
                    if (has_bracket || in_fadein_preview) {
                        int eff_sel = has_bracket ? sel_idx : 0;
                        float fade = std::min(1.0f, float(logo_peak) / 185.0f);
                        int ix0 = int(60 * sx);
                        int ix1 = int(258 * sx);
                        int iw = ix1 - ix0;
                        static const char *kMdMenuLabels[4] = {
                            "觀看開場動畫",
                            "建立新角色",
                            "繼續冒險",
                            "關於《火星之旅》",
                        };
                        static const char *kMdMenuSelLabels[4] = {
                            "「 觀看開場動畫 」",
                            "「 建立新角色 」",
                            "「 繼續冒險 」",
                            "「 關於《火星之旅》 」",
                        };
                        int mfont_px = std::max(13, (15 * scale_factor) / 2); /* 15px@2x, 30px@4x */
                        g_rt.se_menu_visible = has_bracket;
                        g_rt.se_menu_count = has_bracket ? 4 : 0;
                        g_rt.se_menu_sel = eff_sel;
                        g_rt.se_menu_x0 = int(26 * sx);
                        g_rt.se_menu_x1 = int(292 * sx);
                        if (has_bracket && g_rt.se_menu_target >= 0) {
                            if (g_rt.se_menu_target >= 4) {
                                g_rt.se_menu_target = -1;
                                g_rt.se_menu_last_sent_sel = -1;
                                g_rt.se_menu_step_cooldown = 0;
                                g_rt.se_menu_steps_left = 0;
                            } else if (eff_sel == g_rt.se_menu_target) {
                                BIOS_AddKeyToBuffer(0x1C0D); /* Enter */
                                g_rt.se_menu_target = -1;
                                g_rt.se_menu_last_sent_sel = -1;
                                g_rt.se_menu_step_cooldown = 0;
                                g_rt.se_menu_steps_left = 0;
                            } else if (g_rt.se_menu_last_sent_sel == eff_sel && g_rt.se_menu_step_cooldown > 0) {
                                /* Wait for MARTIAN.EXE full backBuf redraw + VID_waitRetrace before sending next arrow */
                                g_rt.se_menu_step_cooldown--;
                            } else if (g_rt.se_menu_steps_left <= 0) {
                                g_rt.se_menu_target = -1;
                                g_rt.se_menu_last_sent_sel = -1;
                                g_rt.se_menu_step_cooldown = 0;
                            } else {
                                BIOS_AddKeyToBuffer((g_rt.se_menu_target > eff_sel) ? 0x5000 /* Down */ : 0x4800 /* Up */);
                                g_rt.se_menu_last_sent_sel = eff_sel;
                                g_rt.se_menu_step_cooldown = 25;
                                g_rt.se_menu_steps_left--;
                            }
                        }
                        for (int i = 0; i < 4; ++i) {
                            int by = kMdRowBy[i];
                            int ry0_m = int((by + 2) * sy);
                            int rh_m = int(14 * sy);
                            g_rt.se_menu_ry0[i] = int(by * sy);
                            g_rt.se_menu_ry1[i] = int((by + 17) * sy);
                            bool is_sel = (has_bracket && i == eff_sel);
                            bool is_hov = (g_rt.mouse_surf_x >= g_rt.se_menu_x0 && g_rt.mouse_surf_x < g_rt.se_menu_x1 &&
                                           g_rt.mouse_surf_y >= g_rt.se_menu_ry0[i] && g_rt.mouse_surf_y < g_rt.se_menu_ry1[i]);
                            /* Seamless interior fill: keeps 100% of original Victorian left/right filigree & horizontal rules */
                            uint8_t fr = bg_r, fg = bg_g, fb = bg_b;
                            if (is_hov && !is_sel) {
                                fr = uint8_t(std::min(255, int(bg_r) + int(22 * fade)));
                                fg = uint8_t(std::min(255, int(bg_g) + int(18 * fade)));
                                fb = uint8_t(std::min(255, int(bg_b) + int(12 * fade)));
                            }
                            FillRect32(out_base, out_w, out_h, out_pitch, ix0, ry0_m, iw, rh_m, fr, fg, fb, rs, gs, bs);
                            const char *lbl = (is_sel || is_hov) ? kMdMenuSelLabels[i] : kMdMenuLabels[i];
                            uint8_t tr = uint8_t((is_sel ? 255 : (is_hov ? 252 : 228)) * fade);
                            uint8_t tg = uint8_t((is_sel ? 236 : (is_hov ? 218 : 196)) * fade);
                            uint8_t tb = uint8_t((is_sel ? 128 : (is_hov ? 140 : 148)) * fade);
                            /* Subtle shadow for crisp legibility against any palette */
                            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                                   ix0 + scale_factor / 2, ry0_m + scale_factor / 2, iw, rh_m,
                                                   mfont_px, lbl,
                                                   uint8_t(10 * fade), uint8_t(8 * fade), uint8_t(6 * fade),
                                                   rs, gs, bs);
                            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch,
                                                   ix0, ry0_m, iw, rh_m,
                                                   mfont_px, lbl, tr, tg, tb, rs, gs, bs);
                        }
                    }
                }
            }
            return;
        }
        g_rt.launcher_click_btns.clear();
        g_rt.launcher_click_anywhere_continue = false;
        std::string all_cap_zh;
        for (const auto &cap : g_rt.launcher_captions) {
            if (!cap.raw_zh.empty()) {
                all_cap_zh += cap.raw_zh;
                all_cap_zh.push_back('\n');
            }
        }
        bool is_name_prompt = (all_cap_zh.find("如何稱呼您") != std::string::npos ||
                               all_cap_zh.find("如何稱呼自己") != std::string::npos ||
                               all_cap_zh.find("您的名字") != std::string::npos);
        bool has_choice_a = (all_cap_zh.find("(A)") != std::string::npos ||
                             all_cap_zh.find("A)") != std::string::npos ||
                             all_cap_zh.find("(a)") != std::string::npos);
        bool has_choice_b = (all_cap_zh.find("(B)") != std::string::npos ||
                             all_cap_zh.find("B)") != std::string::npos ||
                             all_cap_zh.find("(b)") != std::string::npos);
        bool has_choice_c = (all_cap_zh.find("(C)") != std::string::npos ||
                             all_cap_zh.find("C)") != std::string::npos ||
                             all_cap_zh.find("(c)") != std::string::npos);
        int choice_count = (!is_name_prompt && has_choice_a && has_choice_b) ? (has_choice_c ? 3 : 2) : 0;

        WindowOverlay dummy_w;
        for (const auto &cap : g_rt.launcher_captions) {
            int eff_y0 = cap.y0;
            int eff_y1 = cap.y1;
            if (choice_count > 0 && !cap.fill_bg && eff_y1 > 183) {
                int shift = eff_y1 - 183;
                eff_y0 = std::max(152, eff_y0 - shift);
                eff_y1 = std::max(eff_y0 + 10, eff_y1 - shift);
            }
            int rx0 = int(cap.x0 * sx);
            int ry0 = int(eff_y0 * sy);
            int rx1 = int(cap.x1 * sx);
            int ry1 = int(eff_y1 * sy);
            int rw = std::max(1, rx1 - rx0);
            int rh = std::max(line_h_px, ry1 - ry0);
            if (cap.fill_bg) {
                uint8_t bg_r = 0, bg_g = 0, bg_b = 0;
                GetPalRgb(vga_pal_rgba, cap.bg_pal, bg_r, bg_g, bg_b);
                FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, bg_r, bg_g, bg_b, rs, gs, bs);
            }
            dummy_w.fg_pal = cap.fg_pal;
            dummy_w.bg_pal = cap.bg_pal;
            dummy_w.red_pal = cap.fg_pal;
            dummy_w.prompt_pal = cap.fg_pal;
            int pad_x = scale_factor;
            for (size_t row = 0; row < cap.lines.size(); ++row) {
                int ly = ry0 + int(row) * line_h_px;
                if (ly >= ry1) break;
                int tx = rx0 + pad_x;
                if (cap.center) {
                    int exact_w = 0;
                    for (const auto &ch : cap.lines[row].chars) {
                        const CachedGlyph &cg = g_rt.font.GetGlyph(font_px, ch.cp);
                        if (cg.valid) exact_w += cg.advance_px;
                    }
                    if (exact_w < rw) tx = rx0 + (rw - exact_w) / 2;
                }
                if (!cap.fill_bg) {
                    /* Subtle 1px dark shadow for cutscene subtitles over artwork */
                    WindowOverlay shadow_w = dummy_w;
                    shadow_w.fg_pal = 0;
                    DrawStyledLine32(out_base, out_w, out_h, out_pitch,
                                     tx + scale_factor / 2, ly + baseline_ofs + scale_factor / 2,
                                     ly, line_h_px, rx1, ry0, ry1, font_px,
                                     cap.lines[row], shadow_w, vga_pal_rgba, rs, gs, bs);
                }
                DrawStyledLine32(out_base, out_w, out_h, out_pitch,
                                 tx, ly + baseline_ofs, ly, line_h_px,
                                 rx1, ry0, ry1, font_px,
                                 cap.lines[row], dummy_w, vga_pal_rgba, rs, gs, bs);
            }
            /* Preserve native blinking input cursor & typed character name (e.g. SAVAGE.EXE
             * name prompt & virtue quiz cursor) by relocating any live non-bg VGA ink inside
             * the suppressed caption box right below our translated Chinese lines. */
            if (cap.fill_bg && vga_src_8bpp && vga_w >= 320 && vga_h >= 200) {
                uint8_t bg_r = 0, bg_g = 0, bg_b = 0;
                GetPalRgb(vga_pal_rgba, cap.bg_pal, bg_r, bg_g, bg_b);
                int first_ink_vy = -1;
                int last_ink_vy = -1;
                for (int vy = cap.y0; vy < std::min(200, cap.y1); ++vy) {
                    bool row_has_ink = false;
                    for (int vx = cap.x0; vx < std::min(320, cap.x1); ++vx) {
                        uint8_t pr = 0, pg = 0, pb = 0;
                        SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                        if (std::abs(int(pr) - int(bg_r)) > 6 ||
                            std::abs(int(pg) - int(bg_g)) > 6 ||
                            std::abs(int(pb) - int(bg_b)) > 6) {
                            row_has_ink = true;
                            break;
                        }
                    }
                    if (row_has_ink) {
                        if (first_ink_vy < 0) first_ink_vy = vy;
                        last_ink_vy = vy;
                    }
                }
                if (first_ink_vy >= 0) {
                    int dst_base_y = std::min(ry0 + int(cap.lines.size()) * line_h_px + scale_factor * 2,
                                              std::max(ry0, ry1 - line_h_px));
                    int span_h = std::min(16, last_ink_vy - first_ink_vy + 1);
                    for (int dy_v = 0; dy_v < span_h; ++dy_v) {
                        int vy = first_ink_vy + dy_v;
                        int oy0 = dst_base_y + int(dy_v * sy);
                        int oy1 = dst_base_y + int((dy_v + 1) * sy);
                        if (oy0 >= ry1) break;
                        for (int vx = cap.x0; vx < std::min(320, cap.x1); ++vx) {
                            uint8_t pr = 0, pg = 0, pb = 0;
                            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, pr, pg, pb);
                            if (std::abs(int(pr) - int(bg_r)) <= 6 &&
                                std::abs(int(pg) - int(bg_g)) <= 6 &&
                                std::abs(int(pb) - int(bg_b)) <= 6) {
                                continue;
                            }
                            int ox0 = int(vx * sx);
                            int ox1 = int((vx + 1) * sx);
                            FillRect32(out_base, out_w, out_h, out_pitch,
                                       ox0, oy0, std::max(1, ox1 - ox0), std::max(1, oy1 - oy0),
                                       pr, pg, pb, rs, gs, bs);
                        }
                    }
                }
            }
        }

        /* Interactive mouse controls during character creation / launcher dialogue:
         * - Choice questions: clickable [ 選 A ] [ 選 B ] ([ 選 C ]) buttons below caption
         * - Narrative lines: clickable [ 點擊繼續 ] pill + click-anywhere to advance
         * - Name input: keyboard-only hint (clicks do not inject Space) */
        auto draw_launcher_btn = [&](int vx0, int vy0, int vw, int vh,
                                     const char *lbl, uint16_t bios_key, bool clickable) {
            int bx0 = int(vx0 * sx), by0 = int(vy0 * sy);
            int bw = int(vw * sx), bh = int(vh * sy);
            bool hov = clickable &&
                       (g_rt.mouse_surf_x >= bx0 && g_rt.mouse_surf_x < bx0 + bw &&
                        g_rt.mouse_surf_y >= by0 && g_rt.mouse_surf_y < by0 + bh);
            int bt = std::max(1, scale_factor / 2);
            uint8_t fr = hov ? 88 : (clickable ? 38 : 20);
            uint8_t fg = hov ? 66 : (clickable ? 30 : 16);
            uint8_t fb = hov ? 28 : (clickable ? 20 : 12);
            uint8_t br = hov ? 244 : (clickable ? 176 : 96);
            uint8_t bg = hov ? 206 : (clickable ? 138 : 78);
            uint8_t bb = hov ? 104 : (clickable ? 68 : 48);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, fr, fg, fb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bt, br, bg, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0 + bh - bt, bw, bt, br, bg, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bt, bh, br, bg, bb, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0 + bw - bt, by0, bt, bh, br, bg, bb, rs, gs, bs);
            int bfpx = std::max(10, 5 * scale_factor + scale_factor / 2);
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh,
                                   bfpx, lbl,
                                   hov ? 255 : (clickable ? 244 : 186),
                                   hov ? 246 : (clickable ? 222 : 172),
                                   hov ? 188 : (clickable ? 152 : 142),
                                   rs, gs, bs);
            if (clickable) {
                g_rt.launcher_click_btns.push_back({bx0, by0, bx0 + bw, by0 + bh, bios_key});
            }
        };

        if (choice_count == 2) {
            draw_launcher_btn(88,  185, 64, 13, g_rt.gamepad.mode_active ? "[X] 選擇 A" : "選擇 A", 0x1E61, true);
            draw_launcher_btn(168, 185, 64, 13, g_rt.gamepad.mode_active ? "[Y] 選擇 B" : "選擇 B", 0x3062, true);
        } else if (choice_count == 3) {
            draw_launcher_btn(54,  185, 62, 13, g_rt.gamepad.mode_active ? "[X] 選擇 A" : "選擇 A", 0x1E61, true);
            draw_launcher_btn(129, 185, 62, 13, g_rt.gamepad.mode_active ? "[Y] 選擇 B" : "選擇 B", 0x3062, true);
            draw_launcher_btn(204, 185, 62, 13, g_rt.gamepad.mode_active ? "[RB] 選擇 C" : "選擇 C", 0x2E63, true);
        } else if (is_name_prompt) {
            draw_launcher_btn(156, 186, 158, 12,
                              g_rt.gamepad.mode_active ? "[LB] 快速輸入 Avatar 或鍵盤輸入" : "鍵盤輸入英文姓名按 Enter",
                              0, false);
        } else {
            g_rt.launcher_click_anywhere_continue = true;
            draw_launcher_btn(242, 186, 72, 12, g_rt.gamepad.mode_active ? "[A] 繼續 →" : "點擊繼續 →", 0x3920, true);
        }
        return;
    }

    bool in_gets = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0);

    /* Composite full-rect windows: Window 2 (Talk) and Window 3 (Message Log) */
    g_rt.win2_sb_x0 = g_rt.win2_sb_y0 = g_rt.win2_sb_x1 = g_rt.win2_sb_y1 = 0;
    g_rt.win2_sb_max_scroll = 0;
    for (int widx : {2, 3}) {
        auto &w = g_rt.win[widx];
        if (!w.active || w.cols <= 0 || w.rows <= 0) continue;

        int rx0 = int(w.origin_x * 8 * sx);
        int ry0 = int(w.origin_y * 8 * sy);
        int rw = int(w.cols * 8 * sx);
        int rh = int(w.rows * 8 * sy);

        uint8_t bg_r = 160, bg_g = 148, bg_b = 112;
        GetPalRgb(vga_pal_rgba, w.bg_pal, bg_r, bg_g, bg_b);
        FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, bg_r, bg_g, bg_b, rs, gs, bs);

        uint8_t active_talk_op = (widx == 2) ? DetectActiveTalkInputOp() : 0;
        /* OP_GETDIGIT (0xFC) waits in CON_getch() without calling CON_printf or CON_gets:
         * append a clean prompt line once so the player immediately sees the blinking cursor. */
        if (widx == 2 && !in_gets && !g_rt.win2_waiting_pause && active_talk_op == 0xFC) {
            uint16_t cur_tpc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
            if (g_rt.win2_last_digit_prompt_pc != cur_tpc) {
                g_rt.win2_last_digit_prompt_pc = cur_tpc;
                GlyphMeasurer measurer = g_rt.font.MakeMeasurer(14);
                CommitResult cr = ValidateAndLayout({{"數量 (0–9)：", SpanStyle::Prompt}},
                                                    WindowInnerWidth2x(2), measurer);
                if (cr.committed) {
                    if (!w.lines.empty() && !w.lines.back().chars.empty()) {
                        w.AppendLines({StyledLine{}}, false);
                    }
                    w.AppendLines(cr.lines, false);
                    w.input_echo.clear();
                    w.show_cursor = true;
                    w.scroll_offset = 0;
                }
            }
        }

        std::string askc_choices = (widx == 2 && !in_gets) ? DetectActiveAskChoices() : std::string();
        bool pin_bye = false;
        bool has_clues = false;
        std::vector<MatchedTopicPill> topic_pills;
        if (widx == 2 && in_gets && w.rows >= 6) {
            topic_pills = BuildMatchedTopicPills(pin_bye, has_clues);
        }
        bool show_unified_bar = (widx == 2 && in_gets && w.rows >= 6 && (!topic_pills.empty() || pin_bye));
        bool show_getint_bar = (widx == 2 && in_gets && !show_unified_bar && active_talk_op == 0xFB && w.rows >= 6);
        bool show_getstr_bar = (widx == 2 && in_gets && !show_unified_bar && active_talk_op == 0xF9 && w.rows >= 6);
        bool show_getdigit_bar = (widx == 2 && !in_gets && !g_rt.win2_waiting_pause && askc_choices.empty() && active_talk_op == 0xFC && w.rows >= 6);
        bool show_askc_bar = (widx == 2 && !in_gets && !askc_choices.empty() && w.rows >= 6);
        bool show_pause_bar = (widx == 2 && !in_gets && askc_choices.empty() && !show_getdigit_bar && g_rt.win2_waiting_pause && w.rows >= 6);
        if (widx == 2) {
            g_rt.win2_nav_items.clear();
            int bar_kind = show_unified_bar ? 1 : (show_getint_bar ? 2 : (show_getdigit_bar ? 3 : (show_askc_bar ? 4 : (show_pause_bar ? 5 : 0))));
            uint16_t cur_tpc = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Talk_PC));
            if (bar_kind != g_rt.win2_focus_bar_kind || cur_tpc != g_rt.win2_focus_pc) {
                g_rt.win2_focus_bar_kind = bar_kind;
                g_rt.win2_focus_pc = cur_tpc;
                /* Auto-focus first chip on Y/N or single-digit choice bars (and on unified bar in gamepad mode)
                 * so pressing A/Enter works right away without extra navigation. */
                g_rt.win2_focus_idx = (bar_kind == 3 || bar_kind == 4 || (bar_kind == 1 && g_rt.gamepad.mode_active)) ? 0 : -1;
            }
            g_rt.win2_focus_pin_bye = (show_unified_bar && pin_bye);
        }
        bool any_bottom_bar = (show_unified_bar || show_getint_bar || show_getstr_bar || show_getdigit_bar || show_askc_bar || show_pause_bar);
        int bar_h = any_bottom_bar ? (line_h_px + 2 * scale_factor) : 0;
        int bar_top_gap = any_bottom_bar ? std::max(2, scale_factor) : 0;
        int avail_rows = any_bottom_bar ? std::max(1, (rh - bar_h - bar_top_gap) / line_h_px) : w.rows;
        int text_clip_y1 = any_bottom_bar ? (ry0 + avail_rows * line_h_px) : (ry0 + rh);
        int bar_y0 = ry0 + rh - bar_h;

        int n_lines = int(w.lines.size());
        int max_scroll = std::max(0, n_lines - avail_rows);
        if (widx == 2) {
            if (w.scroll_offset < 0) w.scroll_offset = 0;
            if (w.scroll_offset > max_scroll) w.scroll_offset = max_scroll;
            g_rt.win2_sb_max_scroll = max_scroll;
            g_rt.win2_sb_avail_rows = avail_rows;
        } else {
            w.scroll_offset = 0;
        }
        bool show_sb = (widx == 2 && max_scroll > 0);
        int sb_w = show_sb ? (3 * scale_factor) : 0;
        int text_clip_x1 = rx0 + rw - scale_factor - (show_sb ? (sb_w + 2 * scale_factor) : 0);

        int pad_x = scale_factor;
        int start_ln = std::max(0, n_lines - avail_rows - w.scroll_offset);
        for (int row = 0; row < avail_rows && (start_ln + row) < n_lines; ++row) {
            bool is_last = (start_ln + row == n_lines - 1);
            int ly = ry0 + row * line_h_px;
            std::string extra;
            if (is_last) {
                extra = !w.ime_buffer.empty() ? w.ime_buffer : w.input_echo;
                if (!w.ime_hint.empty() && extra.empty()) extra = w.ime_hint;
            }
            DrawStyledLine32(
                out_base, out_w, out_h, out_pitch,
                rx0 + pad_x, ly + baseline_ofs, ly, line_h_px,
                text_clip_x1, ry0, text_clip_y1,
                font_px,
                w.lines[size_t(start_ln + row)],
                w, vga_pal_rgba, rs, gs, bs,
                extra,
                is_last && w.show_cursor && (w.scroll_offset == 0),
                (widx == 2 && in_gets));
        }

        /* Sleek right-edge scrollbar for Window 2 dialogue history */
        if (show_sb) {
            int sb_x0 = rx0 + rw - sb_w;
            int sb_y0 = ry0 + scale_factor;
            int sb_h = std::max(16, (text_clip_y1 - ry0) - 2 * scale_factor);
            int sb_y1 = sb_y0 + sb_h;
            uint8_t tr_r = uint8_t(std::max(0, int(bg_r) - 28));
            uint8_t tr_g = uint8_t(std::max(0, int(bg_g) - 26));
            uint8_t tr_b = uint8_t(std::max(0, int(bg_b) - 22));
            FillRect32(out_base, out_w, out_h, out_pitch, sb_x0, sb_y0, sb_w, sb_h, tr_r, tr_g, tr_b, rs, gs, bs);

            int thumb_h = std::max(8 * scale_factor, (sb_h * avail_rows) / std::max(1, n_lines));
            if (thumb_h > sb_h) thumb_h = sb_h;
            int travel = std::max(0, sb_h - thumb_h);
            /* scroll_offset==0 -> thumb at bottom; scroll_offset==max_scroll -> thumb at top */
            int thumb_y0 = sb_y0 + (max_scroll > 0 ? ((max_scroll - w.scroll_offset) * travel) / max_scroll : travel);
            int thumb_y1 = thumb_y0 + thumb_h;

            bool sb_hover = (g_rt.mouse_surf_x >= sb_x0 && g_rt.mouse_surf_x < sb_x0 + sb_w &&
                             g_rt.mouse_surf_y >= sb_y0 && g_rt.mouse_surf_y < sb_y1);
            uint8_t th_r = sb_hover ? uint8_t(std::max(0, int(bg_r) - 82)) : uint8_t(std::max(0, int(bg_r) - 64));
            uint8_t th_g = sb_hover ? uint8_t(std::max(0, int(bg_g) - 74)) : uint8_t(std::max(0, int(bg_g) - 58));
            uint8_t th_b = sb_hover ? uint8_t(std::max(0, int(bg_b) - 58)) : uint8_t(std::max(0, int(bg_b) - 44));
            FillRect32(out_base, out_w, out_h, out_pitch,
                       sb_x0 + 1, thumb_y0, std::max(2, sb_w - 2), thumb_h,
                       th_r, th_g, th_b, rs, gs, bs);

            g_rt.win2_sb_x0 = sb_x0;
            g_rt.win2_sb_y0 = sb_y0;
            g_rt.win2_sb_x1 = sb_x0 + sb_w;
            g_rt.win2_sb_y1 = sb_y1;
            g_rt.win2_sb_thumb_y0 = thumb_y0;
            g_rt.win2_sb_thumb_y1 = thumb_y1;
        }

        if (show_unified_bar) {
            DrawTopicClueBar32(out_base, out_w, out_h, out_pitch,
                               rx0, bar_y0, rw, bar_h,
                               scale_factor, w, vga_pal_rgba, rs, gs, bs,
                               topic_pills, pin_bye, has_clues);
        } else if (show_getint_bar) {
            std::vector<std::pair<std::string, std::string>> btns = {
                {"1", "1"}, {"2", "2"}, {"3", "3"}, {"5", "5"}, {"10", "10"}, {"取消", "0"}
            };
            DrawWin2ChoiceBar32(out_base, out_w, out_h, out_pitch,
                                rx0, bar_y0, rw, bar_h,
                                scale_factor, w, vga_pal_rgba, rs, gs, bs, btns, false);
        } else if (show_getdigit_bar) {
            std::vector<std::pair<std::string, std::string>> btns = {
                {"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"}, {"取消", "0"}
            };
            DrawWin2ChoiceBar32(out_base, out_w, out_h, out_pitch,
                                rx0, bar_y0, rw, bar_h,
                                scale_factor, w, vga_pal_rgba, rs, gs, bs, btns, true);
        } else if (show_getstr_bar) {
            std::vector<std::pair<std::string, std::string>> btns = {{"鍵盤輸入後按 Enter 送出", "\r"}};
            DrawWin2ChoiceBar32(out_base, out_w, out_h, out_pitch,
                                rx0, bar_y0, rw, bar_h,
                                scale_factor, w, vga_pal_rgba, rs, gs, bs, btns, true);
        } else if (show_askc_bar) {
            std::vector<std::pair<std::string, std::string>> btns;
            if (askc_choices == "yn" || askc_choices == "ny" || askc_choices == "YN" || askc_choices == "NY") {
                btns.push_back({"Y 是", "y"});
                btns.push_back({"N 否", "n"});
            } else {
                for (char ch : askc_choices) {
                    std::string s(1, ch);
                    std::string lbl = "按 " + std::string(1, char(std::toupper(static_cast<unsigned char>(ch))));
                    btns.push_back({lbl, s});
                }
            }
            DrawWin2ChoiceBar32(out_base, out_w, out_h, out_pitch,
                                rx0, bar_y0, rw, bar_h,
                                scale_factor, w, vga_pal_rgba, rs, gs, bs, btns, true);
        } else if (show_pause_bar) {
            std::vector<std::pair<std::string, std::string>> btns = {{"請按任意鍵或點此繼續", " "}};
            DrawWin2ChoiceBar32(out_base, out_w, out_h, out_pitch,
                                rx0, bar_y0, rw, bar_h,
                                scale_factor, w, vga_pal_rgba, rs, gs, bs, btns, true);
        }

        RestoreMouseCursorOverRect32(
            out_base, out_w, out_h, out_pitch,
            rx0, ry0, rx0 + rw, ry0 + rh,
            w.bg_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
            vga_pal_rgba, rs, gs, bs);
    }

    /* Composite Window 1 tight per-span labels (NEVER covers portraits/paperdoll/slots) */
    const auto &w1 = g_rt.win[1];
    if (w1.active && !w1.panel_labels.empty()) {
        for (const auto &lbl : w1.panel_labels) {
            int rx0 = int(lbl.cell_x * 8 * sx);
            int ry0 = int(lbl.cell_y * 8 * sy);
            int rw = int(lbl.cell_w * 8 * sx);
            int rh = line_h_px;
            uint8_t bg_r = 160, bg_g = 148, bg_b = 112;
            GetPalRgb(vga_pal_rgba, lbl.bg_pal, bg_r, bg_g, bg_b);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, bg_r, bg_g, bg_b, rs, gs, bs);

            int text_x = rx0 + scale_factor;
            if (lbl.center) {
                int exact_w = 0;
                for (const auto &ch : lbl.line.chars) {
                    const CachedGlyph &cg = g_rt.font.GetGlyph(font_px, ch.cp);
                    if (cg.valid) exact_w += cg.advance_px;
                }
                if (exact_w < rw) text_x = rx0 + (rw - exact_w) / 2;
            }
            DrawStyledLine32(
                out_base, out_w, out_h, out_pitch,
                text_x, ry0 + baseline_ofs, ry0, line_h_px,
                rx0 + rw, ry0, ry0 + rh,
                font_px, lbl.line, w1, vga_pal_rgba, rs, gs, bs);

            RestoreMouseCursorOverRect32(
                out_base, out_w, out_h, out_pitch,
                rx0, ry0, rx0 + rw, ry0 + rh,
                lbl.bg_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
                vga_pal_rgba, rs, gs, bs);
        }
    }

    /* Optional Party HP Bars, Status Badges & Carry Weight Bar (Window 1) */
    WOU_ZH_DrawPartyStatusHud32(out_base, out_w, out_h, out_pitch,
                                sx, sy, scale_factor,
                                vga_src_8bpp, vga_w, vga_h, vga_pitch,
                                vga_pal_rgba, rs, gs, bs);

    /* Optional P5 HUD label overlays (MD brass levers & SE command icons) */
    DrawHudLabelsOverlay32(out_base, out_w, out_h, out_pitch,
                           sx, sy, scale_factor,
                           vga_src_8bpp, vga_w, vga_h, vga_pitch,
                           vga_pal_rgba, rs, gs, bs);

    /* Optional Cheats (all OFF by default) */
    WOU_ZH_TickCheats();

    /* Enemy Floating HP Bars & Floating Damage/Heal Popups (strictly clipped to Map Viewport) */
    WOU_ZH_TickAndDrawCombatHud32(out_base, out_w, out_h, out_pitch,
                                  sx, sy, scale_factor,
                                  vga_src_8bpp, vga_w, vga_h, vga_pitch,
                                  vga_pal_rgba, rs, gs, bs);

    /* Ultima VII mouse mode: tick paced action queue & draw drag visual overlay */
    WOU_ZH_TickAndDrawU7Mouse32(out_base, out_w, out_h, out_pitch,
                                sx, sy, scale_factor, rs, gs, bs);

    /* Hover Tooltip for Map Objects/NPCs and Inventory/Equipment Slots */
    WOU_ZH_DrawHoverTooltip32(out_base, out_w, out_h, out_pitch,
                              sx, sy, scale_factor, rs, gs, bs);

    /* Floating Context Menu & 2-Pane Container Loot/Stash Modal */
    WOU_ZH_TickAndDrawContextAndContainer32(out_base, out_w, out_h, out_pitch,
                                            sx, sy, scale_factor, rs, gs, bs);

    /* Integrated In-Game Esc Menu, Save Manager, Journal & Controls Guide (topmost) */
    WOU_ZH_TickAndDrawEscMenu32(out_base, out_w, out_h, out_pitch,
                                sx, sy, scale_factor, rs, gs, bs);

    /* Dynamic Gamepad Prompt Bar (auto-shown on XInput activity, auto-hidden on mouse/kbd) */
    WOU_ZH_DrawGamepadHudBar32(out_base, out_w, out_h, out_pitch,
                               sx, sy, scale_factor, rs, gs, bs);

    /* Always render a crisp high-res pointer cursor above our opaque modals & context menus,
     * OR when the gamepad right-stick virtual mouse cursor is active. */
    if ((g_rt.esc_menu.IsOpen() || g_rt.trade_modal.open || g_rt.cont_modal.open || g_rt.party_modal.open || g_rt.ctx_menu.open ||
         g_rt.gamepad.vcur_vis_frames > 0) &&
        g_rt.mouse_surf_x >= 0 && g_rt.mouse_surf_y >= 0 &&
        g_rt.mouse_surf_x < int(out_w) && g_rt.mouse_surf_y < int(out_h)) {
        static const char *kArrow[18] = {
            "#............",
            "##...........",
            "#W#..........",
            "#WW#.........",
            "#WWW#........",
            "#WWWW#.......",
            "#WWWWW#......",
            "#WWWWWW#.....",
            "#WWWWWWW#....",
            "#WWWWWWWW#...",
            "#WWWWW#####..",
            "#WW#WW#......",
            "#W#.#WW#.....",
            "##..#WW#.....",
            "#....#WW#....",
            ".....#WW#....",
            "......##.....",
            ".............",
        };
        int pix = std::max(1, scale_factor / 2);
        int mx = g_rt.mouse_surf_x;
        int my = g_rt.mouse_surf_y;
        /* Soft drop shadow pass */
        for (int r = 0; r < 18; ++r) {
            for (int c = 0; c < 13; ++c) {
                if (kArrow[r][c] == '.') continue;
                FillRectAlpha32(out_base, out_w, out_h, out_pitch,
                                mx + (c + 1) * pix, my + (r + 1) * pix, pix, pix,
                                0, 0, 0, 115, rs, gs, bs);
            }
        }
        /* Crisp dark outline + warm ivory-gold body */
        for (int r = 0; r < 18; ++r) {
            for (int c = 0; c < 13; ++c) {
                char ch = kArrow[r][c];
                if (ch == '.') continue;
                if (ch == '#') {
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               mx + c * pix, my + r * pix, pix, pix,
                               20, 14, 10, rs, gs, bs);
                } else {
                    uint8_t cr = (r > 9 || c > 5) ? 242 : 255;
                    uint8_t cg = (r > 9 || c > 5) ? 214 : 248;
                    uint8_t cb = (r > 9 || c > 5) ? 132 : 216;
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               mx + c * pix, my + r * pix, pix, pix,
                               cr, cg, cb, rs, gs, bs);
                }
            }
        }
    }
}

} /* namespace */

/* ============================================================================
 * 7. Public C API called by DOSBox-X
 * ============================================================================ */

void WOU_ZH_Init(void) {
    if (g_rt.initialized) return;
    g_rt.initialized = true;

    std::string en = GetEnvStr("WOU_ZH_ENABLED");
    g_rt.font_path = GetEnvStr("WOU_ZH_FONT");
    g_rt.pack_se_path = GetEnvStr("WOU_ZH_PACK_SE");
    g_rt.pack_md_path = GetEnvStr("WOU_ZH_PACK_MD");
    g_rt.log_path = GetEnvStr("WOU_ZH_LOG");
    g_rt.raw_capture = (GetEnvStr("WOU_ZH_RAW_CAPTURE") == "1");
    g_rt.hud_labels_enabled = (GetEnvStr("WOU_ZH_HUD_LABELS") != "0");
    g_rt.hover_tooltip_enabled = (GetEnvStr("WOU_ZH_HOVER_TOOLTIP") != "0");
    g_rt.party_hud_enabled = (GetEnvStr("WOU_ZH_PARTY_HUD") != "0");
    g_rt.combat_hud_enabled = (GetEnvStr("WOU_ZH_COMBAT_HUD") != "0");
    g_rt.context_menu_enabled = (GetEnvStr("WOU_ZH_CONTEXT_MENU") != "0");
    g_rt.quick_heal_enabled = (GetEnvStr("WOU_ZH_QUICK_HEAL") != "0");
    g_rt.gamepad_enabled = (GetEnvStr("WOU_ZH_GAMEPAD") != "0");
    g_rt.disable_ime_on_start = (GetEnvStr("WOU_ZH_DISABLE_IME") != "0");
    {
        std::string cs = GetEnvStr("WOU_ZH_CONTROL_SCHEME");
        for (char &c : cs) c = char(std::tolower(static_cast<unsigned char>(c)));
        g_rt.u7_mouse_enabled = !(cs == "classic" || cs == "0" || cs == "off");
        g_rt.u7_drag_enabled = (GetEnvStr("WOU_ZH_U7_DRAG") != "0");
        g_rt.u7_autowalk_enabled = (GetEnvStr("WOU_ZH_U7_AUTOWALK") != "0");
        g_rt.u7_dblclick_enabled = (GetEnvStr("WOU_ZH_U7_DBLCLICK") != "0");
    }
    {
        std::string cd = GetEnvStr("WOU_ZH_CHEAT_DEBUG_KEYS");
        g_rt.cheat_debug_keys = (cd == "1" || cd == "true" || cd == "on");
        g_rt.cheat_debug_keys_explicit_off = (cd == "0" || cd == "false" || cd == "off");

        std::string cg = GetEnvStr("WOU_ZH_CHEAT_GOD_MODE");
        g_rt.cheat_god_mode = (cg == "1" || cg == "true" || cg == "on");

        std::string cn = GetEnvStr("WOU_ZH_CHEAT_NOCLIP");
        g_rt.cheat_noclip = (cn == "1" || cn == "true" || cn == "on");
        g_rt.cheat_noclip_explicit_off = (cn == "0" || cn == "false" || cn == "off");
        g_rt.cheat_noclip_reset_done = false;
    }

    if (!g_rt.log_path.empty()) {
        g_rt.log_file.open(g_rt.log_path, std::ios::out | std::ios::trunc);
    }

    if (en == "0") {
        g_rt.enabled = false;
        g_rt.Log("Disabled explicitly via WOU_ZH_ENABLED=0 (pure English fallback mode).");
        return;
    }
    if (g_rt.font_path.empty() || (g_rt.pack_se_path.empty() && g_rt.pack_md_path.empty())) {
        g_rt.enabled = false;
        return;
    }

    if (!g_rt.font.Init(g_rt.font_path)) {
        g_rt.enabled = false;
        g_rt.Log("ERROR: FreeType failed to load font: " + g_rt.font_path + " -> English fallback.");
        return;
    }

    /* Optional serif/vintage title font for MD silent-film golden intertitle cards */
    {
        std::vector<std::string> title_cands;
        std::string env_tf = GetEnvStr("WOU_ZH_TITLE_FONT");
        if (!env_tf.empty()) title_cands.push_back(env_tf);
#ifdef _WIN32
        std::string sysroot = GetEnvStr("SystemRoot");
        if (sysroot.empty()) sysroot = GetEnvStr("WINDIR");
        if (!sysroot.empty()) {
            title_cands.push_back(sysroot + "\\Fonts\\NotoSerifTC-VF.ttf");
            title_cands.push_back(sysroot + "\\Fonts\\kaiu.ttf");
            title_cands.push_back(sysroot + "\\Fonts\\mingliu.ttc");
        }
#elif defined(__APPLE__)
        title_cands.push_back("/System/Library/Fonts/Supplemental/Songti.ttc");
        title_cands.push_back("/Library/Fonts/NotoSerifTC-VF.ttf");
        title_cands.push_back("/System/Library/Fonts/STHeiti Medium.ttc");
#endif
        for (const auto &cand : title_cands) {
            if (g_rt.title_font.Init(cand, true)) {
                g_rt.Log("Loaded vintage title font: " + cand);
                break;
            }
        }
    }

    g_rt.enabled = true;
    g_rt.Log("Initialized FreeType font: " + g_rt.font_path +
             " (control_scheme=" + std::string(g_rt.u7_mouse_enabled ? "u7" : "classic") + ")");
}

void WOU_ZH_Shutdown(void) {
    SaveJournal();
    SaveAutomapFow();
    if (g_rt.active_psp != 0) {
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "Shutdown stats: dlg_hits=%u dlg_misses=%u ui_hits=%u obj_hits=%u suppressed=%u vroomm_events=%u",
                 g_rt.stat_dlg_hits, g_rt.stat_dlg_misses, g_rt.stat_ui_hits,
                 g_rt.stat_obj_hits, g_rt.stat_draw_suppressed, g_rt.vroomm_reload_events);
        g_rt.Log(buf);
    }
    g_rt.ResetSession();
    g_rt.title_font.Shutdown();
    g_rt.font.Shutdown();
    if (g_rt.log_file.is_open()) g_rt.log_file.close();
    g_rt.initialized = false;
}

void WOU_ZH_OnDosExecute(const char *dos_name, uint16_t psp_seg) {
    if (!g_rt.initialized) WOU_ZH_Init();
    if (!g_rt.enabled || !dos_name) return;

#ifdef _WIN32
    if (g_rt.disable_ime_on_start) {
        HWND hwnd = GetActiveWindow();
        if (!hwnd) hwnd = GetForegroundWindow();
        if (hwnd) {
            HIMC himc = ImmGetContext(hwnd);
            if (himc) {
                ImmSetOpenStatus(himc, FALSE);
                ImmReleaseContext(hwnd, himc);
            }
        }
    }
#endif

    /* Inspect GAME.EXE as well as SAVAGE.EXE / MARTIAN.EXE launchers (R10 profile switching) */
    std::string nm(dos_name);
    std::string low = nm;
    for (char &c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("game.exe") == std::string::npos &&
        low.find("savage.exe") == std::string::npos &&
        low.find("martian.exe") == std::string::npos) return;

    std::string sha256;
    if (!HashDosFileSha256(dos_name, sha256)) {
        g_rt.Log("Version guard: failed to hash " + nm + " -> disabled.");
        return;
    }

    GameVersionMatch m = IdentifySupportedGameExe(sha256);
    if (!m.matched) {
        g_rt.Log("Version guard REJECT: unsupported EXE sha256=" + sha256 + " -> pure English.");
        g_rt.ResetSession();
        return;
    }

    g_rt.ResetSession();
    g_rt.prof = (m.game_id == "se") ? MakeSeProfile() : MakeMdProfile();
    g_rt.active_psp = dos.psp();
    g_rt.load_seg = uint16_t(psp_seg + 0x10);

    if (m.is_launcher) {
        g_rt.is_launcher = true;
        g_rt.prof.profile_id = m.profile_id;
        const uint8_t kTxtPutsSig[6] = {0x55, 0x8B, 0xEC, 0x1E, 0x56, 0x57};
        if (m.game_id == "se") {
            g_rt.launcher_main_seg = uint16_t(g_rt.load_seg + 0x034C);
            g_rt.launcher_txtputs_seg = uint16_t(g_rt.load_seg + 0x0756);
            g_rt.launcher_txtprintf_seg = uint16_t(g_rt.load_seg + 0x078E);
            g_rt.launcher_off_reset = 0x0822;
            g_rt.launcher_off_fade = 0x07C4;
            g_rt.launcher_off_txtputs = 0x0002;
            g_rt.launcher_off_txtprintf1 = 0x0230;
            g_rt.launcher_off_txtprintf2 = 0x0252;
        } else {
            g_rt.launcher_main_seg = uint16_t(g_rt.load_seg + 0x04FE);
            g_rt.launcher_txtputs_seg = uint16_t(g_rt.load_seg + 0x0E7E);
            g_rt.launcher_off_print = 0x02D5;
            g_rt.launcher_off_fade = 0x05C5;
            g_rt.launcher_off_loadlzc = 0x0197;
            g_rt.launcher_off_txtputs = 0x000A;
        }
        if (!CheckGuestBytes(g_rt.launcher_txtputs_seg, g_rt.launcher_off_txtputs, kTxtPutsSig, 6)) {
            g_rt.Log("Launcher guard REJECT: TXT_puts signature mismatch -> pure English.");
            g_rt.ResetSession();
            return;
        }
        std::string pack_path = (m.game_id == "se") ? g_rt.pack_se_path : g_rt.pack_md_path;
        std::string pack_err;
        if (pack_path.empty() || !g_rt.pack.LoadFromFile(pack_path, m.game_id, "", pack_err)) {
            g_rt.Log("Launcher pack REJECT (" + pack_err + ") -> pure English.");
            g_rt.ResetSession();
            return;
        }
        g_wou_zh_hooks_active = true;
        char lbuf[256];
        snprintf(lbuf, sizeof(lbuf),
                 "ACTIVATED LAUNCHER profile=%s load_seg=%04X main=%04X txtputs=%04X pack_entries=%zu",
                 m.profile_id.c_str(), g_rt.load_seg, g_rt.launcher_main_seg,
                 g_rt.launcher_txtputs_seg, g_rt.pack.EntryCount());
        g_rt.Log(lbuf);
        return;
    }
    g_rt.dgroup_seg = uint16_t(g_rt.load_seg + g_rt.prof.dgroup_delta);
    g_rt.con_seg = uint16_t(g_rt.load_seg + g_rt.prof.con_delta);
    g_rt.obj_seg = uint16_t(g_rt.load_seg + g_rt.prof.obj_delta);
    g_rt.stat_seg = uint16_t(g_rt.load_seg + g_rt.prof.stat_delta);
    g_rt.talkdr_seg = g_rt.prof.has_vroomm ? 0 : uint16_t(g_rt.load_seg + g_rt.prof.talkdr_delta);
    g_rt.stub_talkdr_seg = g_rt.prof.has_vroomm ? uint16_t(g_rt.load_seg + g_rt.prof.stub_talkdr_delta) : 0;

    /* Secondary in-RAM verification: FAR_DATA:0000 == "critical!\n" + CON_printf prologue */
    uint16_t far_seg = uint16_t(g_rt.load_seg + g_rt.prof.far_data_delta);
    std::string fp = ReadGuestCString(far_seg, 0, 16);
    const uint8_t kConPrintfSig[7] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0x56};
    if (fp != "critical!\n" || !CheckGuestBytes(g_rt.con_seg, g_rt.prof.off_CON_printf, kConPrintfSig, 7)) {
        g_rt.Log("Version guard REJECT: in-RAM fingerprint/signature mismatch -> pure English.");
        g_rt.ResetSession();
        return;
    }

    std::string pack_path = (m.game_id == "se") ? g_rt.pack_se_path : g_rt.pack_md_path;
    if (pack_path.empty()) {
        g_rt.Log("No translation pack configured for " + m.game_id + " -> pure English.");
        g_rt.ResetSession();
        return;
    }

    std::string pack_err;
    if (!g_rt.pack.LoadFromFile(pack_path, m.game_id, m.exe_sha256, pack_err)) {
        g_rt.Log("Pack load REJECT (" + pack_err + ") -> pure English fallback.");
        g_rt.ResetSession();
        return;
    }

    /* Auto-load sibling input_aliases.json (or explicit WOU_ZH_ALIAS_{SE,MD}) for Chinese IME alias input */
    std::string alias_path = GetEnvStr((m.game_id == "se") ? "WOU_ZH_ALIAS_SE" : "WOU_ZH_ALIAS_MD");
    if (alias_path.empty()) {
        size_t slash = pack_path.find_last_of("/\\");
        if (slash != std::string::npos) {
            alias_path = pack_path.substr(0, slash + 1) + "input_aliases.json";
        }
    }
    if (!alias_path.empty() && g_rt.aliases.LoadFromJsonFile(alias_path)) {
        g_rt.Log("Loaded input aliases (" + std::to_string(g_rt.aliases.Size()) +
                 ", display_zh=" + std::to_string(g_rt.aliases.DisplayCount()) + "): " + alias_path);
    }
    LoadDiscoveredTopics();
    LoadJournal();
    LoadLookLzcFromDos();
    LoadTalkNamesFromDos();
    LoadAutomapAssetsFromDos();
    LoadAutomapFow();
    ResolveSavePaths();

    g_wou_zh_hooks_active = true;
    char buf[256];
    snprintf(buf, sizeof(buf),
             "ACTIVATED profile=%s load_seg=%04X dgroup=%04X con=%04X pack_entries=%zu",
             g_rt.prof.profile_id.c_str(), g_rt.load_seg, g_rt.dgroup_seg,
             g_rt.con_seg, g_rt.pack.EntryCount());
    g_rt.Log(buf);
}

void WOU_ZH_OnDosTerminate(uint16_t psp_seg) {
    if (g_rt.active_psp != 0 && psp_seg == g_rt.active_psp) {
        SaveJournal();
        SaveAutomapFow();
        char buf[192];
        snprintf(buf, sizeof(buf),
                 "Deactivating on DOS_Terminate psp=%04X (dlg=%u/%u ui=%u obj=%u sup=%u vroomm=%u)",
                 psp_seg, g_rt.stat_dlg_hits, g_rt.stat_dlg_misses,
                 g_rt.stat_ui_hits, g_rt.stat_obj_hits,
                 g_rt.stat_draw_suppressed, g_rt.vroomm_reload_events);
        g_rt.Log(buf);
        g_rt.ResetSession();
    }
}

bool WOU_ZH_OnInstruction(void) {
    if (!g_wou_zh_hooks_active) return false;

    const uint16_t cur_cs = SegValue(cs);
    const uint16_t cur_ip = reg_ip;

    /* ---- Launcher profile fast-path (SAVAGE.EXE & MARTIAN.EXE) ---- */
    if (g_rt.is_launcher) {
        if (g_rt.launcher_suppress_puts && cur_cs == g_rt.launcher_ret_cs && cur_ip == g_rt.launcher_ret_ip) {
            g_rt.launcher_suppress_puts = false;
        }
        if (cur_cs == g_rt.launcher_main_seg) {
            if (cur_ip == g_rt.launcher_off_fade ||
                (g_rt.launcher_off_reset != 0 && cur_ip == g_rt.launcher_off_reset)) {
                g_rt.launcher_captions.clear();
                g_rt.md_menu_active = false;
                return false;
            }
            if (g_rt.launcher_off_loadlzc != 0 && cur_ip == g_rt.launcher_off_loadlzc) {
                /* MARTIAN.EXE LoadLzc(char *filename, int index) at 0x04FE:0x0197 */
                PhysPt sp_pt = PhysMake(SegValue(ss), reg_sp);
                uint16_t fn_off = mem_readw(sp_pt + 4);
                uint16_t idx = mem_readw(sp_pt + 6);
                std::string fname = ReadGuestCString(SegValue(ds), fn_off, 32);
                for (char &c : fname) c = char(std::tolower(static_cast<unsigned char>(c)));
                if (fname == "mdmenu.lzc") {
                    g_rt.md_menu_active = true;
                    g_rt.md_credit_card = -1;
                    g_rt.md_credit_shown = false;
                    g_rt.launcher_captions.clear();
                } else if (fname == "credits.lzc" && idx < 6) {
                    g_rt.md_menu_active = false;
                    g_rt.md_credit_card = int(idx);
                    g_rt.md_credit_shown = true; /* Phase 1: actively revealing/holding this card */
                    g_rt.launcher_captions.clear();
                } else if (fname == "create.lzc" || fname == "title.lzc" ||
                           fname == "endgame.lzc" || fname == "scenetxt.lzc" ||
                           fname.rfind("scene", 0) == 0) {
                    /* Leaving intro/menu to create/scenes */
                    g_rt.md_menu_active = false;
                    g_rt.md_credit_card = -1;
                    g_rt.md_credit_shown = false;
                    g_rt.launcher_captions.clear();
                } else if (!fname.empty()) {
                    /* Next intro animation (lowell/fuse/fair/flash/flight/cabin/mars) loading after hold:
                     * drop to Phase 2 (exit transition guard) so card stays covered during exit wipe
                     * and disappears as soon as the next scene takes over. */
                    g_rt.md_menu_active = false;
                    g_rt.md_credit_shown = false;
                    g_rt.launcher_captions.clear();
                }
                return false;
            }
            if (g_rt.launcher_off_print != 0 && cur_ip == g_rt.launcher_off_print) {
                /* MARTIAN.EXE PrintText(t, x, y, char far *s, char justify, char color) */
                PhysPt sp_pt = PhysMake(SegValue(ss), reg_sp);
                int16_t x = int16_t(mem_readw(sp_pt + 6));
                int16_t y = int16_t(mem_readw(sp_pt + 8));
                uint16_t s_off = mem_readw(sp_pt + 10);
                uint16_t s_seg = mem_readw(sp_pt + 12);
                uint8_t justify = uint8_t(mem_readw(sp_pt + 14) & 0xFF);
                uint8_t color = uint8_t(mem_readw(sp_pt + 16) & 0xFF);
                std::string s = ReadGuestCString(s_seg, s_off, 240);
                g_rt.md_menu_active = false;
                g_rt.md_credit_card = -1;
                g_rt.md_credit_shown = false;
                if (!s.empty()) {
                    /* Clear only prior captions overlapping this line's vertical band so short
                     * input/cursor writes at y=186 do NOT wipe out Freud's name question at y=160,
                     * while full new sentences at y=160 always replace previous lines cleanly! */
                    int y_lo = std::max(0, int(y) - 2);
                    int y_hi = std::min(200, int(y) + ((s.size() >= 12) ? 36 : 10));
                    g_rt.launcher_captions.erase(
                        std::remove_if(g_rt.launcher_captions.begin(), g_rt.launcher_captions.end(),
                                       [&](const RuntimeState::LauncherCaption &c) {
                                           return !(c.y1 <= y_lo || c.y0 >= y_hi);
                                       }),
                        g_rt.launcher_captions.end());
                }
                auto lookup_md_sub = [&](const std::string &raw, std::string &zh_out) -> bool {
                    if (g_rt.pack.LookupUi(4, raw, zh_out)) return true;
                    /* Capture dynamic $P player name from Freud character creation lines (SCENETXT[5]) */
                    auto try_extract = [&](const char *pre, const char *suf) {
                        size_t pl = std::strlen(pre);
                        size_t sl = std::strlen(suf);
                        size_t start = (pl == 0) ? 0 : raw.find(pre);
                        if (start != std::string::npos) {
                            size_t ns = start + pl;
                            size_t pos = raw.find(suf, ns);
                            if (pos != std::string::npos && pos > ns && pos - ns <= 24) {
                                g_rt.launcher_player_name = raw.substr(ns, pos - ns);
                            }
                        }
                    };
                    try_extract("A pleasure, ", ". I am continuing");
                    try_extract("Now, ", ", lie back");
                    try_extract("Try to relax, ", ". Now, answer");
                    try_extract("I thank you for your answers, ", ". My research");
                    try_extract("", ", suppose you discovered");
                    try_extract("I hope my question did not offend you, ", ".");
                    try_extract("If you are ready, ", ", we shall begin");
                    if (!g_rt.launcher_player_name.empty()) {
                        const std::string &pn = g_rt.launcher_player_name;
                        std::string tmpl = raw;
                        bool replaced = false;
                        size_t pos = 0;
                        while ((pos = tmpl.find(pn, pos)) != std::string::npos) {
                            tmpl.replace(pos, pn.size(), "$P");
                            pos += 2;
                            replaced = true;
                        }
                        if (replaced && g_rt.pack.LookupUi(4, tmpl, zh_out)) {
                            pos = 0;
                            while ((pos = zh_out.find("$P", pos)) != std::string::npos) {
                                zh_out.replace(pos, 2, pn);
                                pos += pn.size();
                            }
                            return true;
                        }
                    }
                    return false;
                };
                std::string zh;
                if (!s.empty() && lookup_md_sub(s, zh)) {
                    int cap_x0 = (justify != 0) ? 10 : std::max(6, int(x));
                    int cap_x1 = (justify != 0) ? 310 : 312;
                    auto measurer = g_rt.font.MakeMeasurer(LayoutPxSize());
                    /* Strictly narrower than cap_x0..cap_x1 so NO line can ever clip off the right edge */
                    int max_w_2x = std::max(120, (cap_x1 - cap_x0 - 8) * 2);
                    CommitResult cr = ValidateAndLayout({{zh, SpanStyle::Normal}}, max_w_2x, measurer);
                    if (cr.committed && !cr.lines.empty()) {
                        RuntimeState::LauncherCaption cap;
                        cap.x0 = cap_x0;
                        cap.x1 = cap_x1;
                        int need_h = int(cr.lines.size()) * 8 + 2;
                        int cap_y0 = std::max(0, int(y));
                        if (cap_y0 >= 152 && cap_y0 + need_h > 198) {
                            cap_y0 = std::max(157, 198 - need_h);
                        }
                        cap.y0 = cap_y0;
                        cap.y1 = std::min(200, cap_y0 + need_h);
                        cap.fg_pal = color;
                        cap.fill_bg = false;
                        cap.center = (justify != 0);
                        cap.raw_zh = zh;
                        cap.lines = std::move(cr.lines);
                        g_rt.launcher_captions.push_back(std::move(cap));
                        g_rt.launcher_ret_ip = mem_readw(sp_pt + 0);
                        g_rt.launcher_ret_cs = mem_readw(sp_pt + 2);
                        g_rt.launcher_suppress_puts = true;
                        g_rt.stat_ui_hits++;
                    }
                }
                return false;
            }
        }
        if (g_rt.prof.game_id == "se" &&
            cur_cs == g_rt.launcher_txtprintf_seg &&
            (cur_ip == g_rt.launcher_off_txtprintf1 || cur_ip == g_rt.launcher_off_txtprintf2)) {
            /* SAVAGE.EXE cdecl far TXT_printf(char far *fmt, ...):
             * Catches ALL launcher strings including virtue quiz (a)/(b) choices without trailing \n. */
            PhysPt sp_pt = PhysMake(SegValue(ss), reg_sp);
            uint16_t s_off = mem_readw(sp_pt + 4);
            uint16_t s_seg = mem_readw(sp_pt + 6);
            std::string s = ReadGuestCString(s_seg, s_off, 256);
            std::string zh;
            if (!s.empty() && g_rt.pack.LookupUi(4, s, zh)) {
                uint16_t ds_seg = SegValue(ds);
                uint16_t surf_off = mem_readw(PhysMake(ds_seg, 0x2B72));
                int16_t left = 0x19, top = 0x88, right = 0x125, bottom = 0xB3;
                uint8_t fg = 0, bg = 15, just = 0;
                if (surf_off != 0) {
                    left = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 4)));
                    top = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 6)));
                    right = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 8)));
                    bottom = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 10)));
                    fg = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x0A));
                    bg = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x0B));
                    just = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x10));
                }
                auto measurer = g_rt.font.MakeMeasurer(LayoutPxSize());
                int max_w_2x = std::max(80, (int(right) - int(left)) * 2 - 4);
                CommitResult cr = ValidateAndLayout({{zh, SpanStyle::Normal}}, max_w_2x, measurer);
                if (cr.committed && !cr.lines.empty()) {
                    if (g_rt.launcher_captions.empty()) {
                        RuntimeState::LauncherCaption cap;
                        cap.x0 = left; cap.y0 = top; cap.x1 = right; cap.y1 = bottom;
                        cap.fg_pal = fg; cap.bg_pal = bg;
                        cap.fill_bg = true; cap.center = (just != 0);
                        cap.raw_zh = zh;
                        cap.lines = std::move(cr.lines);
                        g_rt.launcher_captions.push_back(std::move(cap));
                    } else {
                        auto &cap = g_rt.launcher_captions.back();
                        if (!cap.lines.empty() && !cap.lines.back().chars.empty()) {
                            /* Add clean visual paragraph break before (a)/(b) choice prompt */
                            if (s.rfind("Will you", 0) == 0 || s.rfind("Do you", 0) == 0) {
                                cap.lines.push_back(StyledLine{});
                            }
                        }
                        if (!cap.raw_zh.empty()) cap.raw_zh.push_back('\n');
                        cap.raw_zh += zh;
                        cap.lines.insert(cap.lines.end(), cr.lines.begin(), cr.lines.end());
                    }
                    /* Clean cdecl far return (caller cleans stack) */
                    uint16_t ret_ip = CPU_Pop16();
                    uint16_t ret_cs = CPU_Pop16();
                    SegSet16(cs, ret_cs);
                    reg_eip = ret_ip;
                    g_rt.stat_ui_hits++;
                    g_rt.stat_draw_suppressed++;
                    return true;
                }
            }
            return false;
        }
        if (cur_cs == g_rt.launcher_txtputs_seg && cur_ip == g_rt.launcher_off_txtputs) {
            if (g_rt.launcher_suppress_puts) {
                /* MARTIAN.EXE inside translated PrintText -> skip Pascal TXT_puts(far *s) cleanly (RETF 4) */
                uint16_t ret_ip = CPU_Pop16();
                uint16_t ret_cs = CPU_Pop16();
                reg_sp = uint16_t(reg_sp + 4);
                SegSet16(cs, ret_cs);
                reg_eip = ret_ip;
                g_rt.stat_draw_suppressed++;
                return true;
            }
            if (g_rt.prof.game_id == "se") {
                /* SAVAGE.EXE Pascal TXT_puts(char far *s)
                 * Note: SAVAGE.EXE formats second paragraphs & (a)/(b) choices via "\n%s%P",
                 * so s may begin with one or more leading '\n' before the canonical string. */
                PhysPt sp_pt = PhysMake(SegValue(ss), reg_sp);
                uint16_t s_off = mem_readw(sp_pt + 4);
                uint16_t s_seg = mem_readw(sp_pt + 6);
                std::string s = ReadGuestCString(s_seg, s_off, 256);
                std::string zh;
                bool matched = (!s.empty() && g_rt.pack.LookupUi(4, s, zh));
                bool had_leading_nl = false;
                if (!matched && !s.empty()) {
                    size_t pos = 0;
                    while (pos < s.size() && (s[pos] == '\n' || s[pos] == '\r')) {
                        had_leading_nl = true;
                        ++pos;
                    }
                    if (pos > 0 && pos < s.size()) {
                        std::string stripped = s.substr(pos);
                        matched = g_rt.pack.LookupUi(4, stripped, zh);
                        if (!matched) {
                            while (!stripped.empty() && (stripped.back() == '\n' || stripped.back() == '\r')) {
                                stripped.pop_back();
                            }
                            if (!stripped.empty()) matched = g_rt.pack.LookupUi(4, stripped, zh);
                        }
                    }
                }
                if (matched) {
                    uint16_t ds_seg = SegValue(ds);
                    uint16_t surf_off = mem_readw(PhysMake(ds_seg, 0x2B72));
                    int16_t left = 0x19, top = 0x88, right = 0x125, bottom = 0xB3;
                    uint8_t fg = 0, bg = 15, just = 0;
                    if (surf_off != 0) {
                        left = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 4)));
                        top = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 6)));
                        right = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 8)));
                        bottom = int16_t(mem_readw(PhysMake(ds_seg, surf_off + 10)));
                        fg = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x0A));
                        bg = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x0B));
                        just = mem_readb(PhysMake(ds_seg, 0x2B72 + 0x10));
                    }
                    auto measurer = g_rt.font.MakeMeasurer(LayoutPxSize());
                    int max_w_2x = std::max(80, (int(right) - int(left)) * 2 - 4);
                    CommitResult cr = ValidateAndLayout({{zh, SpanStyle::Normal}}, max_w_2x, measurer);
                    if (cr.committed && !cr.lines.empty()) {
                        if (g_rt.launcher_captions.empty()) {
                            RuntimeState::LauncherCaption cap;
                            cap.x0 = left; cap.y0 = top; cap.x1 = right; cap.y1 = bottom;
                            cap.fg_pal = fg; cap.bg_pal = bg;
                            cap.fill_bg = true; cap.center = (just != 0);
                            cap.raw_zh = zh;
                            cap.lines = std::move(cr.lines);
                            g_rt.launcher_captions.push_back(std::move(cap));
                        } else {
                            auto &cap = g_rt.launcher_captions.back();
                            if (had_leading_nl && !cap.lines.empty() && !cap.lines.back().chars.empty()) {
                                cap.lines.push_back(StyledLine{});
                            }
                            if (!cap.raw_zh.empty()) cap.raw_zh.push_back('\n');
                            cap.raw_zh += zh;
                            cap.lines.insert(cap.lines.end(), cr.lines.begin(), cr.lines.end());
                        }
                        uint16_t ret_ip = CPU_Pop16();
                        uint16_t ret_cs = CPU_Pop16();
                        reg_sp = uint16_t(reg_sp + 4);
                        SegSet16(cs, ret_cs);
                        reg_eip = ret_ip;
                        g_rt.stat_ui_hits++;
                        g_rt.stat_draw_suppressed++;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    /* Check return from active CON_printf first */
    if (g_rt.in_con_printf && cur_cs == g_rt.printf_ret_cs && cur_ip == g_rt.printf_ret_ip) {
        g_rt.in_con_printf = false;
        g_rt.suppress_printf = false;
        g_rt.printf_win = -1;
    }

    /* Fast path: only watched code segments */
    if (cur_cs == g_rt.con_seg) {
        if (cur_ip == g_rt.prof.off_CON_DrawCharCb) {
            uint16_t cur_ss = SegValue(ss);
            uint16_t cur_sp = reg_sp;
            PhysPt sp_pt = PhysMake(cur_ss, cur_sp);
            /* Pascal CON_DrawCharCb(int16 ch, int16 x, int16 y):
             * [SP+4]=y, [SP+6]=x, [SP+8]=ch */
            int16_t cy = int16_t(mem_readw(sp_pt + 4));
            int16_t cx = int16_t(mem_readw(sp_pt + 6));
            int16_t ch = int16_t(mem_readw(sp_pt + 8));

            /* Identify which window owns cell (cx, cy) */
            bool suppress = false;
            if (g_rt.win[2].active &&
                cx >= g_rt.win[2].origin_x && cx < g_rt.win[2].origin_x + g_rt.win[2].cols &&
                cy >= g_rt.win[2].origin_y && cy < g_rt.win[2].origin_y + g_rt.win[2].rows) {
                uint8_t in_gets = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString));
                if (g_rt.suppress_win2_script || g_rt.suppress_printf || in_gets != 0 || ch < 0x20 || ch == ' ') {
                    suppress = true;
                }
            } else if (g_rt.win[3].active &&
                       cx >= g_rt.win[3].origin_x && cx < g_rt.win[3].origin_x + g_rt.win[3].cols &&
                       cy >= g_rt.win[3].origin_y && cy < g_rt.win[3].origin_y + g_rt.win[3].rows) {
                /* Window 3 is rendered cleanly by our high-res overlay; suppress all underlying VGA glyphs
                 * so RestoreMouseCursorOverRect32 never picks up stray English pixels under the cursor. */
                suppress = true;
            } else if (g_rt.suppress_printf && g_rt.printf_win == 1) {
                suppress = true;
            } else if (g_rt.win[1].active && !g_rt.win[1].panel_labels.empty()) {
                /* Window 1 strings without trailing '\n' (e.g. RANGE, CMND, CLOSE, WILD, FLEE,
                 * E:, I:, HP:) are line-buffered inside CON_printf and flushed later by
                 * CON_setClip/CON_gotoxy after suppress_printf is cleared. Suppress any deferred
                 * glyph landing inside an active translated label's exact original guest span. */
                for (const auto &lbl : g_rt.win[1].panel_labels) {
                    if (cy == lbl.orig_cell_y &&
                        cx >= lbl.orig_cell_x && cx < lbl.orig_cell_x + lbl.orig_cell_w) {
                        suppress = true;
                        break;
                    }
                }
            }
            if (!suppress && g_rt.party_hud_enabled && g_rt.dgroup_seg != 0) {
                uint8_t sd = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
                if (sd == 0x90 && cx >= 33 && cx < 40 && cy >= 2 && cy <= 10) {
                    suppress = true; /* High-res Chinese attributes replace VGA STR/DEX/INT/HP/Lev/Exp */
                } else if (sd == 0x91 && cx >= 35 && cx < 40 && cy >= 1 && cy <= 13) {
                    suppress = true; /* High-res HP/MaxHP replaces VGA bitmap HP digits */
                }
            }

            if (suppress) {
                /* Execute exact Pascal RETF 6 without modifying any guest bytes! */
                uint16_t ret_ip = CPU_Pop16();
                uint16_t ret_cs = CPU_Pop16();
                reg_sp = uint16_t(reg_sp + 6);
                SegSet16(cs, ret_cs);
                reg_eip = ret_ip;
                g_rt.stat_draw_suppressed++;
                return true;
            }
            return false;
        }
        if (cur_ip == g_rt.prof.off_CON_printf) {
            HandleConPrintf();
            return false;
        }
        if (cur_ip == g_rt.prof.off_CON_putch) {
            uint8_t in_conv = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation));
            if (in_conv == 0 && g_rt.win[2].active) {
                ClipSnapshot clip = ReadCurrentClip();
                if (clip.win_idx != 2) {
                    g_rt.win[2].Clear();
                    g_rt.win2_book_para.clear();
                    g_rt.suppress_win2_script = false;
                }
            } else if (in_conv != 0 && !g_rt.in_con_printf) {
                HandleTalkScriptChar();
            }
            return false;
        }
        if (cur_ip == g_rt.prof.off_CON_gets) {
            /* OP_GETINT (0xFB) & OP_GETSTR (0xF9) call CON_gets directly without printing
             * "You say:" first. Append a clean Chinese prompt + cursor so input never looks
             * invisible or clipped against the end of the NPC's question line. */
            ClipSnapshot clip = ReadCurrentClip();
            if (clip.win_idx == 2 && g_rt.win[2].active && !g_rt.win[2].show_cursor) {
                uint8_t op = DetectActiveTalkInputOp();
                const char *prompt_zh = (op == 0xFB) ? "數量：" : "輸入：";
                GlyphMeasurer measurer = g_rt.font.MakeMeasurer(14);
                CommitResult cr = ValidateAndLayout({{prompt_zh, SpanStyle::Prompt}},
                                                    WindowInnerWidth2x(2), measurer);
                if (cr.committed) {
                    if (!g_rt.win[2].lines.empty() && !g_rt.win[2].lines.back().chars.empty()) {
                        g_rt.win[2].AppendLines({StyledLine{}}, false);
                    }
                    g_rt.win[2].AppendLines(cr.lines, false);
                }
                g_rt.win[2].input_echo.clear();
                g_rt.win[2].show_cursor = true;
                g_rt.win[2].scroll_offset = 0;
            }
            return false;
        }
        if (cur_ip == g_rt.prof.off_CON_EchoChar) {
            if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0) {
                ClipSnapshot clip = ReadCurrentClip();
                WindowOverlay *tw = nullptr;
                if (clip.win_idx == 2 && g_rt.win[2].active) tw = &g_rt.win[2];
                else if (clip.win_idx == 3 && g_rt.win[3].active) tw = &g_rt.win[3];
                if (tw) {
                    uint16_t ch = mem_readw(PhysMake(SegValue(ss), uint16_t(reg_sp + 4)));
                    if (ch == 8) {
                        if (!tw->input_echo.empty()) tw->input_echo.pop_back();
                    } else if (ch >= 32 && ch < 127 && tw->input_echo.size() < 48) {
                        tw->input_echo.push_back(char(ch));
                    }
                    tw->show_cursor = true;
                }
            }
            return false;
        }
        if (cur_ip == g_rt.prof.off_CON_prompt) {
            g_rt.zh_lines_since_pause = 0;
            if (g_rt.win[2].active) g_rt.win2_waiting_pause = true;
            return false;
        }
        return false;
    }

    if (cur_cs == g_rt.obj_seg && cur_ip == g_rt.prof.off_GetObjectString) {
        g_rt.last_obj_num = int16_t(mem_readw(PhysMake(SegValue(ss), uint16_t(reg_sp + 4))));
        g_rt.last_obj_valid = true;
        return false;
    }

    if (cur_cs == g_rt.stat_seg) {
        if (cur_ip == g_rt.prof.off_STAT_ShowParty ||
            cur_ip == g_rt.prof.off_STAT_ShowPortrait ||
            cur_ip == g_rt.prof.off_STAT_ShowInventory) {
            g_rt.win[1].Clear();
        }
        return false;
    }

    if ((!g_rt.prof.has_vroomm && cur_cs == g_rt.talkdr_seg && cur_ip == g_rt.prof.off_TalkDriver) ||
        (g_rt.prof.has_vroomm && cur_cs == g_rt.stub_talkdr_seg && cur_ip == g_rt.prof.off_TalkDriver)) {
        g_rt.win[1].Clear(); /* Clear prior Party/Inventory labels before ShowPortrait() draws portrait */
        g_rt.win[2].Clear();
        g_rt.win2_pending_prefix.clear();
        g_rt.win2_active_speaker.clear();
        g_rt.win2_pending_speaker_tag.clear();
        g_rt.active_run_start = g_rt.active_run_end = 0xFFFF;
        g_rt.active_run_committed = false;
        g_rt.suppress_win2_script = false;
        g_rt.zh_lines_since_pause = 0;
        g_rt.conv_asked_stems.clear();
        g_rt.topic_bar_page = 0;
        g_rt.win2_nav_items.clear();
        g_rt.win2_focus_idx = -1;
        g_rt.win2_focus_pc = 0xFFFF;
        g_rt.win2_focus_bar_kind = 0;
        g_rt.win2_focus_pin_bye = false;
        g_rt.last_topic_scan_pc = 0xFFFF;
        g_rt.last_topic_scan_npc = -1;
        g_rt.cached_npc_key_blocks.clear();
        g_rt.cached_npc_has_name = false;
        g_rt.cached_npc_has_job = false;
        g_rt.cached_npc_has_bye = false;
        g_rt.cached_npc_has_yes_no = false;
        CheckVroommStatus("TalkDriver");
        return false;
    }

    return false;
}

bool WOU_ZH_IsOverlayVisible(void) {
    if (!g_wou_zh_hooks_active) return false;
    if (g_rt.is_launcher) return !g_rt.launcher_captions.empty() || g_rt.md_credit_card >= 0 || g_rt.hud_labels_enabled;
    return g_rt.win[1].active || g_rt.win[2].active || g_rt.win[3].active ||
           g_rt.hud_labels_enabled || g_rt.u7.lmb_dragging ||
           g_rt.u7.pending_click_active || g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle ||
           g_rt.esc_menu.IsOpen() || g_rt.esc_menu.cmd_stage != RuntimeState::EscCmdStage::Idle ||
           g_rt.cheat_debug_keys || g_rt.cheat_god_mode || g_rt.cheat_noclip ||
           g_rt.cheat_debug_keys_explicit_off || (g_rt.cheat_noclip_explicit_off && !g_rt.cheat_noclip_reset_done);
}

void WOU_ZH_CompositeSurface32(
    uint8_t *out_base, Bitu out_width, Bitu out_height, Bitu out_pitch,
    unsigned int r_shift, unsigned int g_shift, unsigned int b_shift,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba) {
    CompositeAllOverlays32(out_base, out_width, out_height, out_pitch,
                           r_shift, g_shift, b_shift,
                           vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba);
}

bool WOU_ZH_CompositeRGBA8888(
    uint8_t *rgba_buf, Bitu out_width, Bitu out_height,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba) {
    if (!WOU_ZH_IsOverlayVisible()) return false;
    CompositeAllOverlays32(rgba_buf, out_width, out_height, out_width * 4,
                           0u, 8u, 16u,
                           vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba);
    return true;
}

bool WOU_ZH_WantCompositedCapture(void) {
    return g_wou_zh_hooks_active && !g_rt.raw_capture && WOU_ZH_IsOverlayVisible();
}

unsigned int WOU_ZH_GetCaptureScale(Bitu render_out_w, Bitu render_out_h) {
    if (render_out_w >= 1280 || render_out_h >= 800) return 4;
    return 2;
}

/* ============================================================================
 * 8. P4 Interactive Input UX: Clickable Red Keywords, Quick Bar & Chinese IME
 * ============================================================================ */

namespace {

void InjectKeywordToGuest(const std::string &en_keyword, const std::string &display_label = "") {
    if (en_keyword.empty()) return;
    bool has_alpha = false;
    for (unsigned char c : en_keyword) {
        if (std::isalpha(c)) { has_alpha = true; break; }
    }
    if (has_alpha) {
        MarkConvTopicAsked(en_keyword);
        RecordDiscoveredTopic(en_keyword, "");
    }
    /* Erase any partially typed ASCII characters in CON_gets first */
    size_t erase_n = std::min<size_t>(g_rt.win[2].input_echo.size(), 6);
    for (size_t i = 0; i < erase_n; ++i) {
        BIOS_AddKeyToBuffer(0x0E08); /* Backspace */
    }
    /* Inject up to 12 ASCII chars + Enter into DOS BIOS keyboard buffer (max 15 slots) */
    size_t send_len = std::min<size_t>(en_keyword.size(), 12);
    for (size_t i = 0; i < send_len; ++i) {
        unsigned char c = static_cast<unsigned char>(en_keyword[i]);
        if (c >= 0x20 && c < 0x7F) {
            BIOS_AddKeyToBuffer(uint16_t(c));
        }
    }
    BIOS_AddKeyToBuffer(0x1C0D); /* Enter */
    g_rt.win[2].ime_buffer.clear();
    g_rt.win[2].ime_hint.clear();
    if (!display_label.empty()) {
        g_rt.Log("INPUT_INJECT [" + display_label + "] -> " + en_keyword);
    } else {
        g_rt.Log("INPUT_INJECT -> " + en_keyword);
    }
}

void AppendUtf8Codepoint(std::string &out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(char(cp));
    } else if (cp < 0x800u) {
        out.push_back(char(0xC0u | (cp >> 6)));
        out.push_back(char(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(char(0xE0u | (cp >> 12)));
        out.push_back(char(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(char(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(char(0xF0u | (cp >> 18)));
        out.push_back(char(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(char(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(char(0x80u | (cp & 0x3Fu)));
    }
}

} /* namespace */

bool WOU_ZH_IsInTalkInput(void) {
    if (!g_wou_zh_hooks_active || !g_rt.win[2].active) return false;
    return mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0;
}

void WOU_ZH_OnMouseMove(int win_x, int win_y, int surf_w, int surf_h) {
    if (!g_wou_zh_hooks_active || surf_w <= 0 || surf_h <= 0) return;
    int cx = std::max(0, std::min(surf_w - 1, win_x));
    int cy = std::max(0, std::min(surf_h - 1, win_y));
    if (!g_rt.gamepad.in_dispatch) {
        g_rt.gamepad.mode_active = false;
        g_rt.gamepad.vcur_vis_frames = 0;
    }
    g_rt.mouse_surf_x = (cx * g_rt.last_out_w) / surf_w;
    g_rt.mouse_surf_y = (cy * g_rt.last_out_h) / surf_h;
    if (g_rt.win2_focus_idx >= 0 && !g_rt.win2_nav_items.empty()) {
        for (const auto &hs : g_rt.win2_nav_items) {
            if (g_rt.mouse_surf_x >= hs.x0 && g_rt.mouse_surf_x < hs.x1 &&
                g_rt.mouse_surf_y >= hs.y0 && g_rt.mouse_surf_y < hs.y1) {
                g_rt.win2_focus_idx = -1;
                break;
            }
        }
    }
    if (g_rt.esc_menu.IsOpen()) {
        int sx = g_rt.mouse_surf_x, sy = g_rt.mouse_surf_y;
        auto &em = g_rt.esc_menu;
        if (em.page == RuntimeState::EscMenuPage::Automap && em.map_dragging) {
            double tile_px_x = double(em.map_zoom) * (double(g_rt.last_out_w) / 320.0);
            double tile_px_y = double(em.map_zoom) * (double(g_rt.last_out_h) / 200.0);
            if (tile_px_x > 0.1 && tile_px_y > 0.1) {
                int mask = (em.map_view_z == 0) ? 0x3FF : 0xFF;
                int dtx = int((em.map_drag_start_sx - sx) / tile_px_x);
                int dty = int((em.map_drag_start_sy - sy) / tile_px_y);
                em.map_center_x = (em.map_drag_start_cx + dtx) & mask;
                em.map_center_y = (em.map_drag_start_cy + dty) & mask;
            }
            return;
        }
        for (size_t i = 0; i < em.hitboxes.size(); ++i) {
            const auto &hb = em.hitboxes[i];
            if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                if (em.page == RuntimeState::EscMenuPage::Main && i < 9) {
                    em.sel_idx = int(i);
                } else if (em.page == RuntimeState::EscMenuPage::SaveSlots && hb.action_id >= 400 && hb.action_id <= 406) {
                    em.slot_sel = hb.action_id - 400;
                } else if (em.page == RuntimeState::EscMenuPage::LoadSlots && hb.action_id >= 500 && hb.action_id <= 508) {
                    em.slot_sel = hb.action_id - 500;
                } else if (em.page == RuntimeState::EscMenuPage::ConfirmSave && hb.action_id >= 100 && hb.action_id <= 101) {
                    em.sel_idx = hb.action_id - 100;
                } else if (em.page == RuntimeState::EscMenuPage::ConfirmLoad && hb.action_id >= 110 && hb.action_id <= 111) {
                    em.sel_idx = hb.action_id - 110;
                } else if (em.page == RuntimeState::EscMenuPage::ConfirmQuit && hb.action_id >= 120 && hb.action_id <= 122) {
                    em.sel_idx = hb.action_id - 120;
                } else if (em.page == RuntimeState::EscMenuPage::Settings && i > 0) {
                    /* hitboxes[0] is the top-right Back pill; settings rows start at index 1 */
                    em.sel_idx = int(i) - 1;
                }
                break;
            }
        }
        return;
    }
    if (g_rt.cont_modal.open || g_rt.trade_modal.open || g_rt.party_modal.open) {
        return;
    }
    if (g_rt.ctx_menu.open) {
        int sx = g_rt.mouse_surf_x, sy = g_rt.mouse_surf_y;
        auto &cm = g_rt.ctx_menu;
        for (size_t i = 0; i < cm.hitboxes.size(); ++i) {
            const auto &hb = cm.hitboxes[i];
            if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                cm.sel_idx = int(i);
                break;
            }
        }
        return;
    }
    int vx = (cx * 320) / surf_w;
    int vy = (cy * 200) / surf_h;
    if (vx < 0) vx = 0; else if (vx > 319) vx = 319;
    if (vy < 0) vy = 0; else if (vy > 199) vy = 199;
    g_rt.u7.cur_vx = vx;
    g_rt.u7.cur_vy = vy;
    if (g_rt.u7.lmb_down) {
        g_rt.u7.drag_cur_vx = vx;
        g_rt.u7.drag_cur_vy = vy;
        if (g_rt.u7_drag_enabled && !g_rt.u7.lmb_dragging) {
            int dx = std::abs(vx - g_rt.u7.drag_start_vx);
            int dy = std::abs(vy - g_rt.u7.drag_start_vy);
            if (dx >= 7 || dy >= 7) {
                g_rt.u7.lmb_dragging = true;
            }
        }
    }
}

namespace {

int64_t U7NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void U7MoveGuestCursor(int vx, int vy) {
    if (vx < 0) vx = 0; else if (vx > 319) vx = 319;
    if (vy < 0) vy = 0; else if (vy > 199) vy = 199;
    /* DOSBox-X mouse.cpp overwrites mouse.x/y from user_cursor_x/y when !emu
     * (default non-locked mode), so we MUST update user_cursor_x/y first! */
    if (user_cursor_sw > 1 && user_cursor_sh > 1) {
        ::user_cursor_x = int(std::round(double(vx) * double(::user_cursor_sw - 1) / 319.0));
        ::user_cursor_y = int(std::round(double(vy) * double(::user_cursor_sh - 1) / 199.0));
    }
    Mouse_CursorMoved(0.0f, 0.0f, float(vx) / 319.0f, float(vy) / 199.0f, false);
}

bool U7IsInMapView(int vx, int vy) {
    return (vx >= 8 && vx <= 167 && vy >= 16 && vy <= 159);
}

bool U7IsOnAvatarTile(int vx, int vy) {
    /* Active party leader is always centered on map tile (5, 5) = virtual x:[80..95], y:[80..95] */
    return U7IsInMapView(vx, vy) && ((vx >> 4) == 5) && ((vy >> 4) == 5);
}

bool U7IsInRightPanel(int vx, int vy) {
    return (vx >= 183 && vx <= 314 && vy >= 6 && vy <= 118);
}

bool U7IsInEquipOrInvenSlot(int vx, int vy) {
    /* Verified identical hitboxes in SE & MD status.c: STAT_PickInvenSlot / STAT_PickEquipSlot.
     * Intentionally excludes the container back icon (272..287, 16..31) & bottom buttons (y>=102)
     * so clicking them remains 0ms immediate native! */
    if (vx >= 248 && vx < 312 && vy >= 32 && vy < 96) return true;   /* 4x4 inventory grid */
    if (vx >= 208 && vx < 224 && vy >= 16 && vy < 32) return true;   /* head slot */
    if (vx >= 184 && vx < 200 && vy >= 24 && vy < 72) return true;   /* left equip column */
    if (vx >= 232 && vx < 248 && vy >= 24 && vy < 72) return true;   /* right equip column */
    if (vx >= 208 && vx < 224 && vy >= 64 && vy < 96) return true;   /* feet slot */
    return false;
}

bool U7HasPendingCommand(int16_t pc) {
    /* Verified in SE & MD console.c/gameloop.c: PendingCommand is 0x8F (Pass) when idle! */
    return (pc != 0 && pc != 0x8F);
}

bool U7IsGameplayMouseActive() {
    if (!g_rt.u7_mouse_enabled || !g_wou_zh_hooks_active || g_rt.is_launcher) return false;
    if (g_rt.dgroup_seg == 0) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) return false;
    if (g_rt.win[2].active && ReadCurrentClip().win_idx == 2) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) == 0) return false;
    return true;
}

/* Returns party index (0..PartySize-1) of a living party member standing at map pixel (vx, vy),
 * excluding `exclude_party_idx` (-1 to include all). Returns -1 if none. */
int U7FindPartyMemberAtMapPixel(int vx, int vy, int exclude_party_idx) {
    if (!U7IsInMapView(vx, vy) || g_rt.dgroup_seg == 0) return -1;
    int tile_x = vx >> 4;
    int tile_y = vy >> 4;
    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    int wx = (tile_x + int(map_x) - 5) & 0x3FF;
    int wy = (tile_y + int(map_y) - 5) & 0x3FF;
    int wz = int(map_z) & 0x0F;

    int party_sz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (party_sz > 8) party_sz = 8;

    for (int k = 0; k < party_sz; ++k) {
        if (k == exclude_party_idx) continue;
        int npc = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + k))));
        if (npc <= 0 || npc >= 256) continue;
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
        if ((ost & 0x18) != 0) continue; /* Not on map */
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        if ((nst & 0x10) != 0) continue; /* Dead */
        PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + npc * 3));
        uint8_t b0 = mem_readb(pos_pt + 0);
        uint8_t b1 = mem_readb(pos_pt + 1);
        uint8_t b2 = mem_readb(pos_pt + 2);
        int ox = (int(b0) | (int(b1) << 8)) & 0x3FF;
        int oy = ((int(b1) | (int(b2) << 8)) >> 2) & 0x3FF;
        int oz = (b2 >> 4) & 0x0F;
        if (ox == wx && oy == wy && oz == wz) {
            return k;
        }
    }
    return -1;
}

bool U7IsOtherPartyMemberAtMapPixel(int vx, int vy) {
    if (g_rt.dgroup_seg == 0) return false;
    int status_member = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
    return U7FindPartyMemberAtMapPixel(vx, vy, status_member) >= 0;
}

uint16_t U7DigitBiosKey(int digit) {
    if (digit <= 0) return 0x0B30; /* '0' */
    if (digit >= 1 && digit <= 9) return uint16_t(((digit + 1) << 8) | ('0' + digit));
    return 0x0B30;
}

bool U7IsFriendlyLivingNpcAtMapPixel(int vx, int vy) {
    if (!U7IsInMapView(vx, vy) || g_rt.dgroup_seg == 0) return false;
    int tile_x = vx >> 4; /* SCR2TIL(PointerX) */
    int tile_y = vy >> 4; /* SCR2TIL(PointerY) */
    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    int wx = (tile_x + int(map_x) - 5) & 0x3FF;
    int wy = (tile_y + int(map_y) - 5) & 0x3FF;
    int wz = int(map_z) & 0x0F;

    /* Scan NPCs 2..255 (skip 0=unused, 1=Avatar so double-clicking Avatar won't talk to self).
     * Alignment bits (combat.c): NPCStatus[i] & 0x10 = IsDead, NPCStatus[i] & 0x20 = Is_ATKPLR (EVIL/CHAOTIC). */
    for (int i = 2; i < 256; ++i) {
        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + i * 2)));
        if ((shape & 0x3FF) == 0) continue;
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + i)));
        if ((ost & 0x18) != 0) continue; /* Not on map (LOCXYZ == 0) */
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + i)));
        if ((nst & 0x10) != 0) continue; /* Dead */
        if ((nst & 0x20) != 0) continue; /* Hostile (EVIL 0x20 / CHAOTIC 0x60) -> never auto-attack, falls back to Use */

        PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + i * 3));
        uint8_t b0 = mem_readb(pos_pt + 0);
        uint8_t b1 = mem_readb(pos_pt + 1);
        uint8_t b2 = mem_readb(pos_pt + 2);
        int ox = (int(b0) | (int(b1) << 8)) & 0x3FF;
        int oy = ((int(b1) | (int(b2) << 8)) >> 2) & 0x3FF;
        int oz = (b2 >> 4) & 0x0F;
        if (ox == wx && oy == wy && oz == wz) {
            return true;
        }
    }
    return false;
}

bool U7IsContainerOrEquippable(uint16_t obj_typ) {
    if (g_rt.prof.game_id == "se") {
        static const uint16_t kSeCont[9] = {0x3b, 0x3c, 0x102, 0xb5, 0xbc, 0xb7, 0xb6, 0xb8, 0x61};
        for (uint16_t t : kSeCont) if (t == obj_typ) return true;
        if (obj_typ == 0x54 || obj_typ == 0x55 || obj_typ == 0x87) return true; /* neck */
        if (obj_typ == 7 || obj_typ == 8 || obj_typ == 9) return true;          /* chest */
        if (obj_typ == 0x1f || obj_typ == 0x20 || obj_typ == 0x22 || obj_typ == 0x28 ||
            obj_typ == 0x32 || obj_typ == 0x5e || obj_typ == 0x76 || obj_typ == 0x80 ||
            obj_typ == 0x83 || obj_typ == 0xaf || obj_typ == 0xd4) return true; /* 2H */
        if (obj_typ == 2 || obj_typ == 0xd || obj_typ == 0xe || obj_typ == 0xf || obj_typ == 0x43) return true; /* LH */
        static const uint16_t kSe1H[22] = {
            0x01,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x21,0x25,0x27,0x2c,0x34,0x77,0x89,0xb1,0xd0,
            0xce,0xf0,0x15,0x8a,0xd1,0xf1
        };
        for (uint16_t t : kSe1H) if (t == obj_typ) return true;
        return false;
    } else {
        static const uint16_t kMdCont[15] = {
            0x50,0x51,0x52,0x53,0x55,0x56,0x57,0x59,0x130,0x8b,0x155,0x101,0x68,0x11c,0x11d
        };
        for (uint16_t t : kMdCont) if (t == obj_typ) return true;
        if ((obj_typ >= 1 && obj_typ <= 5) ||
            (obj_typ >= 6 && obj_typ <= 8) || obj_typ == 0xea ||
            (obj_typ >= 9 && obj_typ <= 0xf) ||
            (obj_typ >= 0x11 && obj_typ <= 0x17) || obj_typ == 0x5a ||
            (obj_typ >= 0x19 && obj_typ <= 0x1e) ||
            (obj_typ >= 0x21 && obj_typ <= 0x27)) return true;
        static const uint16_t kMd2H[22] = {
            0x2b,0x2c,0x2d,0x2e,0x2f,0x30,0x34,0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x191,
            0xf0,0xf1,0x139,0xa2,0xa1,0x28
        };
        for (uint16_t t : kMd2H) if (t == obj_typ) return true;
        static const uint16_t kMd1H[14] = {0x29,0x2a,0x31,0x32,0x33,0x36,0x37,0x38,0x10,0xf2,0x81,0x105,0x88,0x66};
        for (uint16_t t : kMd1H) if (t == obj_typ) return true;
        static const uint16_t kMdLH[10] = {0x6d,0x6f,0x71,0x73,0x75,0x6e,0x70,0x72,0x74,0x76};
        for (uint16_t t : kMdLH) if (t == obj_typ) return true;
        return false;
    }
}

bool U7ShouldUseOnInvenDoubleClick(int vx, int vy) {
    /* Only for the 4x4 inventory grid (paperdoll equipment slots always unequip natively).
     * Food, potions, keys, tools, books, etc. (not container & not equippable) -> Use ('u')! */
    if (g_rt.dgroup_seg == 0) return false;
    if (!(vx >= 248 && vx < 312 && vy >= 32 && vy < 96)) return false;
    int slot = ((vx - 248) >> 4) + (((vy - 32) >> 4) << 2);
    if (slot < 0 || slot >= 16) return false;
    int16_t obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_InvenSlotObj + slot * 2))));
    if (obj <= 0) return false;
    uint16_t obj_typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FF;
    if (obj_typ == 0) return false;
    return !U7IsContainerOrEquippable(obj_typ);
}

int U7WrappedDelta(int target, int origin) {
    int d = (target - origin) & 0x3FF;
    if (d >= 512) d -= 1024;
    return d;
}

void U7CancelAutoWalk() {
    auto &a = g_rt.u7.act;
    if (a.stage == RuntimeState::U7ActStage::AutoWalk ||
        a.stage == RuntimeState::U7ActStage::SwitchToMember ||
        a.stage == RuntimeState::U7ActStage::WaitSwitchMember) {
        if (a.walk_holding) {
            Mouse_ButtonReleased(0);
            a.walk_holding = false;
        }
        if (a.restore_party_after) {
            a.stage = RuntimeState::U7ActStage::RestorePartyMode;
            a.wait_frames = 2;
            a.timeout_frames = 8;
        } else {
            U7MoveGuestCursor(g_rt.u7.cur_vx, g_rt.u7.cur_vy);
            a = RuntimeState::U7Action{};
        }
    }
}

void U7StartDropFromInventory(int x0, int y0, int x1, int y1) {
    /* Click the HUD Drop icon instead of pressing keyboard 'd', because keyboard 'd' in SE/MD
     * gameloop.c forces StatusMember = Active (resetting a companion's backpack back to Avatar!). */
    auto &a = g_rt.u7.act;
    if (a.walk_holding) Mouse_ButtonReleased(0);
    a = RuntimeState::U7Action{};
    a.hotkey = 0x2064; /* Signals Click1Move to wait for MouseMode != 0 */
    a.use_drop_icon = true;
    a.x0 = x0;
    a.y0 = y0;
    a.has_pos2 = true;
    a.x1 = x1;
    a.y1 = y1;
    a.wait_frames = 0;
    a.timeout_frames = 20;
    a.stage = RuntimeState::U7ActStage::ClickDropIconMove;
    char buf[128];
    snprintf(buf, sizeof(buf), "U7_DROP_ICON p1=(%d,%d) p2=(%d,%d)", x0, y0, x1, y1);
    g_rt.Log(buf);
}

void U7StartMapGetForMember(int x0, int y0, int member_idx) {
    if (g_rt.dgroup_seg == 0) return;
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    uint8_t in_combat = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    int twx = ((x0 >> 4) + int(map_x) - 5) & 0x3FF;
    int twy = ((y0 >> 4) + int(map_y) - 5) & 0x3FF;

    if (member_idx < 0 || member_idx == active || in_combat != 0) {
        /* Active character or in combat: standard Get with auto-walk */
        int dx = U7WrappedDelta(twx, int(map_x));
        int dy = U7WrappedDelta(twy, int(map_y));
        int dist = std::max(std::abs(dx), std::abs(dy));
        auto &a = g_rt.u7.act;
        if (a.walk_holding) Mouse_ButtonReleased(0);
        a = RuntimeState::U7Action{};
        a.hotkey = 0x2267; /* 'g' Get */
        a.x0 = x0; a.y0 = y0;
        a.track_world = true;
        a.target_wx = twx; a.target_wy = twy; a.target_wz = int(map_z);
        a.desired_reach = 1;
        a.last_map_x = int(map_x); a.last_map_y = int(map_y);
        a.timeout_frames = 20;
        a.stage = (!g_rt.u7_autowalk_enabled || dist <= 1 || in_combat != 0)
                      ? RuntimeState::U7ActStage::SendHotkey
                      : RuntimeState::U7ActStage::AutoWalk;
        return;
    }

    int prev_solo = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SoloMember))));
    auto &a = g_rt.u7.act;
    if (a.walk_holding) Mouse_ButtonReleased(0);
    a = RuntimeState::U7Action{};
    a.stage = RuntimeState::U7ActStage::SwitchToMember;
    a.switch_member = member_idx;
    a.prev_solo_member = prev_solo;
    a.restore_party_after = false;
    a.hotkey = 0x2267; /* 'g' Get */
    a.x0 = x0;
    a.y0 = y0;
    a.track_world = true;
    a.target_wx = twx;
    a.target_wy = twy;
    a.target_wz = int(map_z);
    a.desired_reach = 1;
    a.timeout_frames = 18;
    char buf[160];
    snprintf(buf, sizeof(buf), "U7_COMPANION_GET member=%d target=(%d,%d) prev_solo=%d",
             member_idx, twx, twy, prev_solo);
    g_rt.Log(buf);
}

void U7StartAction(uint16_t hotkey, int x0, int y0, bool has_pos2 = false, int x1 = 0, int y1 = 0) {
    auto &a = g_rt.u7.act;
    if (a.walk_holding) Mouse_ButtonReleased(0);
    a = RuntimeState::U7Action{};
    a.hotkey = hotkey;
    a.x0 = x0;
    a.y0 = y0;
    a.has_pos2 = has_pos2;
    a.x1 = x1;
    a.y1 = y1;
    a.wait_frames = 0;
    a.timeout_frames = 20;
    a.stage = (hotkey != 0) ? RuntimeState::U7ActStage::SendHotkey
                            : RuntimeState::U7ActStage::Click1Move;
    char buf[128];
    snprintf(buf, sizeof(buf), "U7_ACT key=%04X p1=(%d,%d) p2=%d(%d,%d)",
             hotkey, x0, y0, has_pos2 ? 1 : 0, x1, y1);
    g_rt.Log(buf);
}

void U7StartMapActionWithWalk(
    uint16_t hotkey, int x0, int y0, int desired_reach,
    bool has_pos2 = false, int x1 = 0, int y1 = 0) {
    if (g_rt.dgroup_seg == 0) {
        U7StartAction(hotkey, x0, y0, has_pos2, x1, y1);
        return;
    }
    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    uint8_t in_combat = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));

    int twx = ((x0 >> 4) + int(map_x) - 5) & 0x3FF;
    int twy = ((y0 >> 4) + int(map_y) - 5) & 0x3FF;
    int dx = U7WrappedDelta(twx, int(map_x));
    int dy = U7WrappedDelta(twy, int(map_y));
    int dist = std::max(std::abs(dx), std::abs(dy));

    /* If auto-walk disabled, already in reach, or in turn-based combat, execute immediately */
    if (!g_rt.u7_autowalk_enabled || dist <= desired_reach || in_combat != 0) {
        U7StartAction(hotkey, x0, y0, has_pos2, x1, y1);
        return;
    }

    auto &a = g_rt.u7.act;
    if (a.walk_holding) Mouse_ButtonReleased(0);
    a = RuntimeState::U7Action{};
    a.stage = RuntimeState::U7ActStage::AutoWalk;
    a.hotkey = hotkey;
    a.x0 = x0;
    a.y0 = y0;
    a.has_pos2 = has_pos2;
    a.x1 = x1;
    a.y1 = y1;
    a.track_world = true;
    a.target_wx = twx;
    a.target_wy = twy;
    a.target_wz = int(map_z);
    a.desired_reach = desired_reach;
    a.last_map_x = int(map_x);
    a.last_map_y = int(map_y);
    a.stuck_frames = 0;
    a.walk_holding = false;
    if (has_pos2) {
        int ewx = ((x1 >> 4) + int(map_x) - 5) & 0x3FF;
        int ewy = ((y1 >> 4) + int(map_y) - 5) & 0x3FF;
        int pdx = U7WrappedDelta(ewx, twx);
        int pdy = U7WrappedDelta(ewy, twy);
        if (pdx == 0 && pdy == 0) {
            pdx = x1 - x0;
            pdy = y1 - y0;
        }
        a.has_push_dir = true;
        a.push_dx = (pdx > 0) ? 1 : ((pdx < 0) ? -1 : 0);
        a.push_dy = (pdy > 0) ? 1 : ((pdy < 0) ? -1 : 0);
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "U7_WALK_ACT key=%04X target=(%d,%d) dist=%d reach=%d push=(%d,%d)",
             hotkey, twx, twy, dist, desired_reach, a.push_dx, a.push_dy);
    g_rt.Log(buf);
}

void DrawDashedLine32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int x0, int y0, int x1, int y1, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    double dist = std::sqrt(double(dx) * dx + double(dy) * dy);
    if (dist < 2.0) return;
    int thick = std::max(2, scale_factor);
    int dash = std::max(6, 4 * scale_factor);
    int gap = std::max(4, 3 * scale_factor);
    int period = dash + gap;
    int steps = int(dist);
    for (int s = 0; s <= steps; s += 2) {
        if ((s % period) >= dash) continue;
        double t = double(s) / dist;
        int px = x0 + int(std::round(dx * t));
        int py = y0 + int(std::round(dy * t));
        FillRect32(out_base, out_w, out_h, out_pitch,
                   px - thick / 2 - 1, py - thick / 2 - 1, thick + 2, thick + 2,
                   24, 18, 10, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch,
                   px - thick / 2, py - thick / 2, thick, thick,
                   255, 224, 96, rs, gs, bs);
    }
}

void DrawBoxOutline32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int x0, int y0, int w, int h, int t,
    uint8_t r, uint8_t g, uint8_t b,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, w, t, r, g, b, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, x0, y0 + h - t, w, t, r, g, b, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, t, h, r, g, b, rs, gs, bs);
    FillRect32(out_base, out_w, out_h, out_pitch, x0 + w - t, y0, t, h, r, g, b, rs, gs, bs);
}

void WOU_ZH_TickAndDrawU7Mouse32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_rt.u7_mouse_enabled || !g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) {
        return;
    }

    bool in_conv = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) ||
                   (g_rt.win[2].active && ReadCurrentClip().win_idx == 2);
    bool in_gets = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0);

    /* Safety release if conversation / modal interrupts right-hold movement */
    if (g_rt.u7.rmb_moving && (in_conv || in_gets)) {
        Mouse_ButtonReleased(0);
        g_rt.u7.rmb_moving = false;
    }

    /* 1. Fire pending single-click Look after 220ms double-click window */
    if (g_rt.u7.pending_click_active) {
        if (in_conv || in_gets || g_rt.u7.lmb_down || g_rt.u7.rmb_moving) {
            g_rt.u7.pending_click_active = false;
        } else if (U7NowMs() - g_rt.u7.pending_click_ms >= 220) {
            int px = g_rt.u7.pending_click_vx;
            int py = g_rt.u7.pending_click_vy;
            g_rt.u7.pending_click_active = false;
            int16_t mm = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
            int16_t pc = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
            if (mm == 0 && !U7HasPendingCommand(pc) && g_rt.u7.act.stage == RuntimeState::U7ActStage::Idle) {
                U7StartAction(0x266C /* 'l' Look */, px, py, false);
            }
        }
    }

    /* 2. Tick paced multi-step synthetic action executor */
    auto &a = g_rt.u7.act;
    if (a.stage != RuntimeState::U7ActStage::Idle) {
        if (in_conv) {
            Mouse_ButtonReleased(0);
            a = RuntimeState::U7Action{};
        } else if (a.wait_frames > 0) {
            a.wait_frames--;
        } else {
            switch (a.stage) {
                case RuntimeState::U7ActStage::SwitchToMember:
                    BIOS_AddKeyToBuffer(U7DigitBiosKey(a.switch_member + 1));
                    a.stage = RuntimeState::U7ActStage::WaitSwitchMember;
                    a.wait_frames = 2;
                    a.timeout_frames = 18;
                    break;
                case RuntimeState::U7ActStage::WaitSwitchMember: {
                    int cur_active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
                    if (cur_active == a.switch_member) {
                        int16_t mx = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
                        int16_t my = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
                        a.restore_party_after = true;
                        a.last_map_x = int(mx);
                        a.last_map_y = int(my);
                        a.stuck_frames = 0;
                        a.stage = g_rt.u7_autowalk_enabled
                                      ? RuntimeState::U7ActStage::AutoWalk
                                      : RuntimeState::U7ActStage::SendHotkey;
                        a.wait_frames = 1;
                    } else if (--a.timeout_frames <= 0) {
                        a.stage = RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = 0;
                    }
                    break;
                }
                case RuntimeState::U7ActStage::WaitInvenSlot: {
                    int mem_idx = a.inven_action_member;
                    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
                    if (psz < 1 || psz > 8) psz = 1;
                    if (mem_idx < 0 || mem_idx >= psz) {
                        a = RuntimeState::U7Action{};
                        break;
                    }
                    int16_t target_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));
                    uint8_t sd = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
                    int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
                    int16_t inv_owner = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InvenOwner)));
                    if (sd == 0x92 && st_mem == mem_idx && inv_owner == target_npc) {
                        int vx = -1, vy = -1;
                        if (a.inven_action_is_equip && g_rt.prof.ds_Equipment != 0) {
                            static const int kEqVx[8] = {216, 192, 192, 192, 240, 240, 240, 216};
                            static const int kEqVy[8] = {24, 32, 48, 64, 32, 48, 64, 72};
                            for (int s = 0; s < 8; ++s) {
                                int16_t eq_obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Equipment + s * 2))));
                                if (eq_obj == a.inven_action_obj) {
                                    vx = kEqVx[s];
                                    vy = kEqVy[s];
                                    break;
                                }
                            }
                        } else if (!a.inven_action_is_equip && g_rt.prof.ds_InvenSlotObj != 0) {
                            for (int s = 0; s < 16; ++s) {
                                int16_t sl_obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_InvenSlotObj + s * 2))));
                                if (sl_obj == a.inven_action_obj) {
                                    vx = 248 + (s % 4) * 16 + 8;
                                    vy = 32 + (s / 4) * 16 + 8;
                                    break;
                                }
                            }
                        }
                        int cmd = a.inven_action_cmd;
                        if (vx >= 0 && vy >= 0) {
                            int16_t fobj = a.inven_action_obj;
                            bool fwaseq = a.inven_action_is_equip;
                            if (cmd == 8) {
                                U7StartAction(0, vx, vy, false);
                                g_rt.u7.act.equip_feedback_obj = fobj;
                                g_rt.u7.act.equip_feedback_was_eq = fwaseq;
                            } else if (cmd == 3) {
                                U7StartAction(0x1675 /* 'u' */, vx, vy, false);
                            } else if (cmd == 6) {
                                U7StartAction(0x266C /* 'l' */, vx, vy, false);
                            } else if (cmd == 9) {
                                a = RuntimeState::U7Action{};
                                a.hotkey = 0x2064;
                                a.use_drop_icon = true;
                                a.x0 = vx;
                                a.y0 = vy;
                                a.has_pos2 = false;
                                a.wait_frames = 0;
                                a.timeout_frames = 20;
                                a.stage = RuntimeState::U7ActStage::ClickDropIconMove;
                            } else {
                                a = RuntimeState::U7Action{};
                            }
                        } else if (--a.timeout_frames > 0) {
                            /* InvenSlotObj[] may still be refreshing from F1..F8: wait & retry */
                            if ((a.timeout_frames % 8) == 0) {
                                BIOS_AddKeyToBuffer(uint16_t(0x3B00 + mem_idx * 0x100));
                                a.wait_frames = 2;
                            }
                        } else {
                            a = RuntimeState::U7Action{};
                            if (g_rt.trade_modal.open) {
                                g_rt.trade_modal.toast_msg = "無法在右側物品欄定位該物件";
                                g_rt.trade_modal.toast_frames = 110;
                            } else {
                                g_rt.hud_toast_msg = "無法在右側物品欄定位該物件";
                                g_rt.hud_toast_frames = 100;
                            }
                        }
                    } else if (--a.timeout_frames <= 0) {
                        a = RuntimeState::U7Action{};
                    } else if ((a.timeout_frames % 8) == 0) {
                        if (sd == 0x90) BIOS_AddKeyToBuffer(0x372A /* '*' */);
                        BIOS_AddKeyToBuffer(uint16_t(0x3B00 + mem_idx * 0x100)); /* F1..F8 */
                        a.wait_frames = 2;
                    }
                    break;
                }
                case RuntimeState::U7ActStage::AutoWalk: {
                    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
                    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
                    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
                    uint8_t in_combat = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
                    if (in_gets || in_combat != 0 || int(map_z) != a.target_wz) {
                        if (a.walk_holding) { Mouse_ButtonReleased(0); a.walk_holding = false; }
                        a.stage = a.restore_party_after ? RuntimeState::U7ActStage::RestorePartyMode
                                                        : RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = 0;
                        break;
                    }
                    int dx = U7WrappedDelta(a.target_wx, int(map_x));
                    int dy = U7WrappedDelta(a.target_wy, int(map_y));
                    int dist = std::max(std::abs(dx), std::abs(dy));

                    auto refresh_target_screen = [&]() {
                        a.x0 = std::max(12, std::min(162, (dx + 5) * 16 + 8));
                        a.y0 = std::max(20, std::min(154, (dy + 5) * 16 + 8));
                        if (a.has_pos2 && a.has_push_dir) {
                            a.x1 = std::max(12, std::min(162, a.x0 + a.push_dx * 16));
                            a.y1 = std::max(20, std::min(154, a.y0 + a.push_dy * 16));
                        }
                    };

                    if (dist <= a.desired_reach) {
                        /* Arrived next to target! Release walking button & execute action */
                        if (a.walk_holding) { Mouse_ButtonReleased(0); a.walk_holding = false; }
                        if (a.open_container_on_arrive >= 0) {
                            int16_t cobj = a.open_container_on_arrive;
                            a = RuntimeState::U7Action{};
                            OpenContainerModal(cobj, true);
                            break;
                        }
                        refresh_target_screen();
                        a.stage = RuntimeState::U7ActStage::SendHotkey;
                        a.wait_frames = 2;
                        a.timeout_frames = 20;
                        break;
                    }

                    if (int(map_x) != a.last_map_x || int(map_y) != a.last_map_y) {
                        a.last_map_x = int(map_x);
                        a.last_map_y = int(map_y);
                        a.stuck_frames = 0;
                    } else {
                        a.stuck_frames++;
                    }
                    if (a.stuck_frames >= 32 || dist > 10) {
                        /* Blocked by obstacle or too far: stop cleanly; still attempt Use/Talk if nearby */
                        if (a.walk_holding) { Mouse_ButtonReleased(0); a.walk_holding = false; }
                        if (dist <= 4 && (a.hotkey == 0x1675 || a.hotkey == 0x1474)) {
                            refresh_target_screen();
                            a.stage = RuntimeState::U7ActStage::SendHotkey;
                            a.wait_frames = 2;
                            a.timeout_frames = 20;
                        } else {
                            a.stage = a.restore_party_after ? RuntimeState::U7ActStage::RestorePartyMode
                                                            : RuntimeState::U7ActStage::RestoreCursor;
                            a.wait_frames = 0;
                        }
                        break;
                    }

                    /* Hold guest left mouse button aimed toward target tile for smooth native walking */
                    int walk_vx = std::max(12, std::min(162, (dx + 5) * 16 + 8));
                    int walk_vy = std::max(20, std::min(154, (dy + 5) * 16 + 8));
                    U7MoveGuestCursor(walk_vx, walk_vy);
                    if (!a.walk_holding) {
                        Mouse_ButtonPressed(0);
                        a.walk_holding = true;
                    }

                    /* Draw subtle destination ring on target tile while auto-walking */
                    if (dx >= -4 && dx <= 4 && dy >= -4 && dy <= 4) {
                        int tx0 = int(((dx + 5) * 16) * sx);
                        int ty0 = int(((dy + 5) * 16) * sy);
                        int tw = int(16 * sx);
                        int th = int(16 * sy);
                        int border = std::max(2, scale_factor);
                        DrawBoxOutline32(out_base, out_w, out_h, out_pitch,
                                         tx0 - 1, ty0 - 1, tw + 2, th + 2, border + 1,
                                         20, 16, 10, rs, gs, bs);
                        DrawBoxOutline32(out_base, out_w, out_h, out_pitch,
                                         tx0, ty0, tw, th, border,
                                         140, 232, 255, rs, gs, bs);
                    }
                    break;
                }
                case RuntimeState::U7ActStage::ClickDropIconMove: {
                    int ix = (g_rt.prof.game_id == "se") ? 52 : 96;
                    int iy = (g_rt.prof.game_id == "se") ? 187 : 179;
                    U7MoveGuestCursor(ix, iy);
                    a.stage = RuntimeState::U7ActStage::ClickDropIconDown;
                    a.wait_frames = 1;
                    break;
                }
                case RuntimeState::U7ActStage::ClickDropIconDown: {
                    int ix = (g_rt.prof.game_id == "se") ? 52 : 96;
                    int iy = (g_rt.prof.game_id == "se") ? 187 : 179;
                    U7MoveGuestCursor(ix, iy);
                    Mouse_ButtonPressed(0);
                    a.stage = RuntimeState::U7ActStage::ClickDropIconUp;
                    a.wait_frames = 1;
                    break;
                }
                case RuntimeState::U7ActStage::ClickDropIconUp: {
                    int ix = (g_rt.prof.game_id == "se") ? 52 : 96;
                    int iy = (g_rt.prof.game_id == "se") ? 187 : 179;
                    U7MoveGuestCursor(ix, iy);
                    Mouse_ButtonReleased(0);
                    a.stage = RuntimeState::U7ActStage::Click1Move;
                    a.wait_frames = 2;
                    a.timeout_frames = 20;
                    break;
                }
                case RuntimeState::U7ActStage::SendHotkey:
                    BIOS_AddKeyToBuffer(a.hotkey);
                    a.stage = RuntimeState::U7ActStage::Click1Move;
                    a.wait_frames = 1;
                    a.timeout_frames = 20;
                    break;
                case RuntimeState::U7ActStage::Click1Move:
                    if (a.hotkey != 0) {
                        int16_t mm = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
                        if (mm == 0) {
                            if (--a.timeout_frames > 0) break;
                            /* Game refused command (e.g. aboard vehicle); abort cleanly */
                            a.stage = a.restore_party_after ? RuntimeState::U7ActStage::RestorePartyMode
                                                            : RuntimeState::U7ActStage::RestoreCursor;
                            a.wait_frames = 0;
                            break;
                        }
                    }
                    U7MoveGuestCursor(a.x0, a.y0);
                    a.stage = RuntimeState::U7ActStage::Click1Down;
                    a.wait_frames = 1;
                    break;
                case RuntimeState::U7ActStage::Click1Down:
                    U7MoveGuestCursor(a.x0, a.y0);
                    Mouse_ButtonPressed(0);
                    a.stage = RuntimeState::U7ActStage::Click1Up;
                    a.wait_frames = 1;
                    break;
                case RuntimeState::U7ActStage::Click1Up:
                    U7MoveGuestCursor(a.x0, a.y0);
                    Mouse_ButtonReleased(0);
                    if (a.has_pos2) {
                        a.stage = RuntimeState::U7ActStage::WaitBeforeClick2;
                        a.wait_frames = 3;
                    } else if (a.restore_party_after) {
                        a.stage = RuntimeState::U7ActStage::RestorePartyMode;
                        a.wait_frames = 3;
                        a.timeout_frames = 8;
                    } else {
                        a.stage = RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = (a.equip_feedback_obj >= 0x100) ? 4 : 1;
                    }
                    break;
                case RuntimeState::U7ActStage::WaitBeforeClick2: {
                    /* Support stackable items ("How many?" -> ds_InGetString != 0): pause until player confirms */
                    if (in_gets) {
                        a.saw_in_gets = true;
                        break;
                    }
                    if (a.saw_in_gets) {
                        a.saw_in_gets = false;
                        a.wait_frames = 2;
                        break;
                    }
                    int16_t pc = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
                    int16_t mm = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
                    if (!U7HasPendingCommand(pc) && mm == 0) {
                        /* First click failed (Nothing / Out of range) -> do NOT send stray 2nd click! */
                        a.stage = a.restore_party_after ? RuntimeState::U7ActStage::RestorePartyMode
                                                        : RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = 0;
                    } else {
                        a.stage = RuntimeState::U7ActStage::Click2Move;
                        a.wait_frames = 0;
                    }
                    break;
                }
                case RuntimeState::U7ActStage::Click2Move:
                    U7MoveGuestCursor(a.x1, a.y1);
                    a.stage = RuntimeState::U7ActStage::Click2Down;
                    a.wait_frames = 1;
                    break;
                case RuntimeState::U7ActStage::Click2Down:
                    U7MoveGuestCursor(a.x1, a.y1);
                    Mouse_ButtonPressed(0);
                    a.stage = RuntimeState::U7ActStage::Click2Up;
                    a.wait_frames = 1;
                    break;
                case RuntimeState::U7ActStage::Click2Up:
                    U7MoveGuestCursor(a.x1, a.y1);
                    Mouse_ButtonReleased(0);
                    a.stage = a.restore_party_after ? RuntimeState::U7ActStage::RestorePartyMode
                                                    : RuntimeState::U7ActStage::RestoreCursor;
                    a.wait_frames = a.restore_party_after ? 3 : 1;
                    break;
                case RuntimeState::U7ActStage::RestorePartyMode: {
                    int cur_solo = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SoloMember))));
                    if (cur_solo == a.prev_solo_member) {
                        a.restore_party_after = false;
                        a.stage = RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = 1;
                        break;
                    }
                    int16_t pc = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
                    int16_t mm = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
                    if (mm != 0 || U7HasPendingCommand(pc)) {
                        BIOS_AddKeyToBuffer(0x011B); /* Esc any lingering command first */
                        a.wait_frames = 2;
                        break;
                    }
                    if (a.timeout_frames <= 0) a.timeout_frames = 8;
                    BIOS_AddKeyToBuffer((a.prev_solo_member < 0) ? 0x0B30 : U7DigitBiosKey(a.prev_solo_member + 1));
                    if (--a.timeout_frames <= 0) {
                        a.restore_party_after = false;
                        a.stage = RuntimeState::U7ActStage::RestoreCursor;
                        a.wait_frames = 2;
                    } else {
                        a.wait_frames = 4;
                    }
                    break;
                }
                case RuntimeState::U7ActStage::RestoreCursor:
                    if (a.equip_feedback_obj >= 0x100 && g_rt.trade_modal.open && g_rt.dgroup_seg != 0) {
                        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + a.equip_feedback_obj)));
                        bool now_eq = ((ost & 0x18u) == 0x18u);
                        std::string nm = LookupObjDisplayNameZh(a.equip_feedback_obj);
                        if (nm.empty()) nm = "裝備";
                        if (now_eq && !a.equip_feedback_was_eq) {
                            g_rt.trade_modal.toast_msg = "✓ 已裝備：" + nm;
                        } else if (!now_eq && a.equip_feedback_was_eq) {
                            g_rt.trade_modal.toast_msg = "✓ 已卸下：" + nm;
                        } else {
                            g_rt.trade_modal.toast_msg = a.equip_feedback_was_eq
                                                             ? "無法卸下「" + nm + "」（背包可能已滿）"
                                                             : "無法裝備「" + nm + "」（部位已有裝備或不可穿戴）";
                        }
                        g_rt.trade_modal.toast_frames = 135;
                    }
                    U7MoveGuestCursor(g_rt.u7.cur_vx, g_rt.u7.cur_vy);
                    a = RuntimeState::U7Action{};
                    break;
                case RuntimeState::U7ActStage::Idle:
                    break;
            }
        }
    }

    /* 3. Draw high-res drag visual overlay when dragging an object */
    if (g_rt.u7.lmb_dragging && !in_conv && !in_gets) {
        int s_vx = g_rt.u7.drag_start_vx;
        int s_vy = g_rt.u7.drag_start_vy;
        int c_vx = g_rt.u7.drag_cur_vx;
        int c_vy = g_rt.u7.drag_cur_vy;

        /* Highlight start tile/slot */
        int box_vx = (g_rt.u7.drag_start_zone == RuntimeState::U7Zone::Map)
                         ? ((s_vx >> 4) << 4)
                         : std::max(0, s_vx - 8);
        int box_vy = (g_rt.u7.drag_start_zone == RuntimeState::U7Zone::Map)
                         ? ((s_vy >> 4) << 4)
                         : std::max(0, s_vy - 8);
        int bx0 = int(box_vx * sx);
        int by0 = int(box_vy * sy);
        int bw = int(16 * sx);
        int bh = int(16 * sy);
        int border = std::max(2, scale_factor);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch,
                         bx0 - 1, by0 - 1, bw + 2, bh + 2, border + 1,
                         24, 18, 10, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch,
                         bx0, by0, bw, bh, border,
                         255, 224, 96, rs, gs, bs);

        /* Dashed gold connector line */
        int sx0 = int(s_vx * sx);
        int sy0 = int(s_vy * sy);
        int sx1 = int(c_vx * sx);
        int sy1 = int(c_vy * sy);
        DrawDashedLine32(out_base, out_w, out_h, out_pitch, sx0, sy0, sx1, sy1, scale_factor, rs, gs, bs);

        /* Context-sensitive zh-TW floating action badge */
        const char *badge = "取消拖曳";
        bool valid_drop = false;
        if (g_rt.u7.drag_start_zone == RuntimeState::U7Zone::Map) {
            int active_idx = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
            int16_t st_disp = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay)));
            int16_t st_mem = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember)));
            uint8_t in_cbt = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
            int map_pm = U7FindPartyMemberAtMapPixel(c_vx, c_vy, -1);
            bool same_tile = ((s_vx >> 4) == (c_vx >> 4)) && ((s_vy >> 4) == (c_vy >> 4));
            if (U7IsInRightPanel(c_vx, c_vy)) {
                badge = (st_disp == 0x92 && st_mem != active_idx && in_cbt == 0) ? "交給夥伴" : "拾取";
                valid_drop = true;
            } else if (map_pm >= 0 && !same_tile && (map_pm == active_idx || in_cbt == 0)) {
                badge = (map_pm != active_idx) ? "交給夥伴" : "拾取";
                valid_drop = true;
            } else if (U7IsInMapView(c_vx, c_vy)) {
                badge = "移動至…";
                valid_drop = true;
            }
        } else if (g_rt.u7.drag_start_zone == RuntimeState::U7Zone::EquipInvenSlot) {
            if (U7IsInMapView(c_vx, c_vy)) {
                badge = U7IsOtherPartyMemberAtMapPixel(c_vx, c_vy) ? "交給夥伴" : "丟棄至此";
                valid_drop = true;
            } else if (U7IsInRightPanel(c_vx, c_vy)) {
                badge = "移動／放入…";
                valid_drop = true;
            }
        }

        int bfont = std::max(12, 6 * scale_factor);
        int bpad = 3 * scale_factor;
        int bw_px = std::max(44 * scale_factor, int(std::strlen(badge)) * (bfont / 2) + bpad * 2);
        int bh_px = bfont + 4 * scale_factor;
        int bpos_x = sx1 + 8 * scale_factor;
        int bpos_y = sy1 - bh_px - 4 * scale_factor;
        if (bpos_x + bw_px > int(out_w) - 4) bpos_x = sx1 - bw_px - 6 * scale_factor;
        if (bpos_x < 4) bpos_x = 4;
        if (bpos_y < 4) bpos_y = sy1 + 10 * scale_factor;
        if (bpos_y + bh_px > int(out_h) - 4) bpos_y = int(out_h) - bh_px - 4;

        uint8_t bg_r = valid_drop ? 34 : 58;
        uint8_t bg_g = valid_drop ? 28 : 24;
        uint8_t bg_b = valid_drop ? 18 : 22;
        uint8_t bd_r = valid_drop ? 236 : 184;
        uint8_t bd_g = valid_drop ? 196 : 112;
        uint8_t bd_b = valid_drop ? 92 : 96;
        FillRect32(out_base, out_w, out_h, out_pitch, bpos_x, bpos_y, bw_px, bh_px, bg_r, bg_g, bg_b, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bpos_x, bpos_y, bw_px, bh_px,
                         std::max(1, scale_factor / 2), bd_r, bd_g, bd_b, rs, gs, bs);
        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, bpos_x, bpos_y, bw_px, bh_px,
                               bfont, badge,
                               valid_drop ? 255 : 228,
                               valid_drop ? 238 : 186,
                               valid_drop ? 168 : 176,
                               rs, gs, bs);
    }
}

/* ============================================================================
 * 8B. Party HP Bars, Status Badges, Carry Weight Bar & Hover Tooltip (SE / MD)
 * ============================================================================ */

void DrawUtf8TextAligned32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int cx0, int cy0, int cw, int ch,
    int font_px, const char *utf8, int align,
    uint8_t fg_r, uint8_t fg_g, uint8_t fg_b,
    unsigned int rs, unsigned int gs, unsigned int bs);

struct StatusBadgeSpec {
    const char *label = nullptr;
    uint8_t bg_r = 0, bg_g = 0, bg_b = 0;
    uint8_t fg_r = 255, fg_g = 255, fg_b = 255;
};

StatusBadgeSpec GetPrimaryNpcStatusBadge(uint8_t npc, uint8_t nst, uint8_t ost) {
    const bool is_md = (g_rt.prof.game_id == "md");
    if (nst & 0x10) return {"陣亡", 122, 28, 28, 255, 224, 220};
    if (nst & 0x08) return {"中毒", 34, 114, 46, 214, 255, 214};
    if (is_md && (nst & 0x01)) return {"失溫", 44, 108, 166, 224, 246, 255};
    if (nst & 0x02) return {"麻痺", 126, 44, 132, 255, 222, 255};
    if (nst & 0x04) return {"昏睡", 66, 74, 114, 228, 236, 255};
    if (ost & 0x04) return {"魅惑", 142, 48, 98, 255, 226, 240};
    if ((ost & 0x80) && npc != 1) return {"失控", 46, 78, 128, 218, 238, 255};
    if (!is_md && (nst & 0x01)) return {"守護", 142, 108, 30, 255, 246, 200};
    return {};
}

void WOU_ZH_DrawPartyStatusHud32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_rt.party_hud_enabled || !g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) {
        return;
    }
    if (g_rt.win[2].active || g_rt.esc_menu.IsOpen()) return;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) return;

    /* Fade / black-screen guard: verify right-panel paper has visible brightness */
    bool paper_ok = false;
    static const int kPaperProbeX[2] = {206, 292};
    for (int px : kPaperProbeX) {
        uint8_t pr = 0, pg = 0, pb = 0;
        SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, px, 10, pr, pg, pb);
        if (int(pr) + int(pg) + int(pb) >= 90) { paper_ok = true; break; }
    }
    if (!paper_ok) return;

    const bool is_md = (g_rt.prof.game_id == "md");
    uint8_t status_disp = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
    /* Always read live TextWindows[1].bg (offset +7 inside 9-byte tClipInfo) so background
     * matches SE/MD paper color seamlessly even when win[1].active is false! */
    uint8_t paper_pal = (g_rt.prof.ds_TextWindows != 0)
                            ? mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_TextWindows + 9 + 7)))
                            : (g_rt.win[1].active ? g_rt.win[1].bg_pal : uint8_t(72));

    if (status_disp == 0x90 && g_rt.prof.ds_DEXTE != 0 && g_rt.prof.ds_INTEL != 0 &&
        g_rt.prof.ds_ExpPoints != 0) {
        /* Portrait & Character Attributes View (STAT_ShowPortrait):
         * Cover original low-res English STR/DEX/INT/HP/HM/Lev/Exper strictly inside the paper
         * frame (MD x=262..311, SE x=262..313) with clean inner text margins (264..308 / 310). */
        int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
        int party_sz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (st_mem < 0 || st_mem >= party_sz || st_mem >= 8) return;
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + st_mem)));

        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
        int str_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc))));
        int dex_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_DEXTE + npc))));
        int int_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_INTEL + npc))));
        bool md_talent_a = false;
        if (is_md) {
            bool cursed = (ost & 0x40) != 0;
            bool wild = (ost & 0x80) != 0;
            if (npc <= 15 && g_rt.prof.ds_Talents != 0) {
                uint16_t tw = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Talents + npc * 2)));
                md_talent_a = ((tw & 0x0Fu) != 0);
            }
            if (cursed) str_v -= 3;
            if (md_talent_a) str_v -= 3;
            if (wild) str_v += 3;
            if (str_v < 1) str_v = 1; else if (str_v > 30) str_v = 30;
            if (cursed && (dex_v -= 3) < 1) dex_v = 1;
            if (wild && (dex_v += 3) > 30) dex_v = 30;
            if (nst & 0x04) dex_v = 1;
            if ((cursed || (wild && npc != 1)) && (int_v -= 3) < 1) int_v = 1;
        }
        uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
        uint8_t max_hp = ComputeNpcMaxHp(npc);
        uint16_t lvl_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Level));
        uint16_t lvl_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Level + 2)));
        int lvl_v = (lvl_seg != 0) ? int(mem_readb(PhysMake(lvl_seg, uint16_t(lvl_off + npc)))) : 1;
        uint16_t exp_v = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ExpPoints + npc * 2)));
        bool dead = (nst & 0x10) != 0;

        uint8_t paper_r = 192, paper_g = 160, paper_b = 64;
        GetPalRgb(vga_pal_rgba, paper_pal, paper_r, paper_g, paper_b);
        int bg_vx0 = 262;
        int bg_vx1 = is_md ? 311 : 313;
        int px0 = int(bg_vx0 * sx);
        int py0 = int(15 * sy);
        int pw  = int((bg_vx1 - bg_vx0) * sx);
        int ph  = int(82 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, paper_r, paper_g, paper_b, rs, gs, bs);

        int fpx = std::max(10, 5 * scale_factor);
        int micro_px = std::max(9, 4 * scale_factor + scale_factor / 2);
        int col_vx0 = 264;
        int col_vx1 = is_md ? 308 : 310;
        int col_x = int(col_vx0 * sx);
        int col_w = int((col_vx1 - col_vx0) * sx);

        auto draw_stat_row = [&](int vy, const char *lbl, const std::string &val,
                                 uint8_t vr, uint8_t vg, uint8_t vb) {
            int ry = int(vy * sy);
            int rh = int(10 * sy);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, col_x, ry, col_w, rh,
                                  fpx, lbl, 0, 52, 36, 18, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, col_x, ry, col_w, rh,
                                  fpx, val.c_str(), 2, vr, vg, vb, rs, gs, bs);
        };

        auto stat_rgb = [&](bool cursed_c, bool wild_c, bool mag_c, uint8_t &r, uint8_t &g, uint8_t &b) {
            r = 28; g = 20; b = 10;
            if (is_md) {
                if (mag_c) { r = 132; g = 34; b = 136; }
                else if (cursed_c) { r = 30; g = 88; b = 172; }
                else if (wild_c) { r = 24; g = 56; b = 132; }
            }
        };

        uint8_t r = 28, g = 20, b = 10;
        stat_rgb((ost & 0x40) != 0, (ost & 0x80) != 0, md_talent_a, r, g, b);
        draw_stat_row(16, "力量", std::to_string(str_v), r, g, b);

        stat_rgb((ost & 0x40) != 0, (ost & 0x80) != 0, false, r, g, b);
        draw_stat_row(26, "敏捷", std::to_string(dex_v), r, g, b);

        stat_rgb((ost & 0x40) != 0, (ost & 0x80) != 0 && npc != 1, false, r, g, b);
        draw_stat_row(36, "智力", std::to_string(int_v), r, g, b);

        int eff_hp = dead ? 0 : std::min<int>(hp, max_hp);
        int pct = (max_hp > 0) ? ((eff_hp * 100) / int(max_hp)) : 0;
        uint8_t hr = 28, hg = 20, hb = 10;
        if (dead || hp < 10 || pct < 30) { hr = 186; hg = 26; hb = 24; }
        else if (nst & 0x08) { hr = 18; hg = 122; hb = 34; }
        else if (is_md && (nst & 0x01)) { hr = 24; hg = 92; hb = 166; }
        char hpbuf[24];
        snprintf(hpbuf, sizeof(hpbuf), "%d/%d", int(hp), int(max_hp));
        draw_stat_row(47, "體力", hpbuf, hr, hg, hb);

        /* Compact HP bar right under 體力 */
        int bx0 = col_x;
        int by0 = int(58 * sy);
        int bw  = col_w;
        int bh  = std::max(5, int(4 * sy));
        FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, 42, 34, 24, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, 1, 24, 18, 12, rs, gs, bs);
        int fw = (max_hp > 0) ? (((bw - 2) * eff_hp) / int(max_hp)) : 0;
        if (eff_hp > 0 && fw < 2) fw = 2;
        if (fw > 0 && bh > 2) {
            uint8_t fr = (pct >= 60) ? 56 : ((pct >= 30) ? 228 : 216);
            uint8_t fg = (pct >= 60) ? 178 : ((pct >= 30) ? 166 : 58);
            uint8_t fb = (pct >= 60) ? 74 : ((pct >= 30) ? 42 : 50);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0 + 1, by0 + 1, fw, bh - 2, fr, fg, fb, rs, gs, bs);
        }

        draw_stat_row(65, "等級", std::to_string(lvl_v), 28, 20, 10);
        draw_stat_row(75, "經驗", std::to_string(exp_v), 28, 20, 10);

        StatusBadgeSpec badge = GetPrimaryNpcStatusBadge(npc, nst, ost);
        if (badge.label) {
            int tx0 = col_x;
            int ty0 = int(87 * sy);
            int tw  = col_w;
            int th  = std::max(10, int(9 * sy));
            FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th,
                       badge.bg_r, badge.bg_g, badge.bg_b, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th, 1, 28, 20, 14, rs, gs, bs);
            DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th,
                                   micro_px, badge.label,
                                   badge.fg_r, badge.fg_g, badge.fg_b, rs, gs, bs);
        }

        RestoreMouseCursorOverRect32(
            out_base, out_w, out_h, out_pitch,
            px0, py0, px0 + pw, py0 + ph,
            paper_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
            vga_pal_rgba, rs, gs, bs);
        return;
    }

    if (status_disp == 0x91) {
        /* Party Overview: replace low-res VGA HP digits with crisp high-res HP/MaxHP on the top row,
         * and draw a clean full-width HP progress bar (plus status badge when afflicted) below. */
        int party_sz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (party_sz <= 0) return;
        if (party_sz > 8) party_sz = 8;
        int first = (is_md && g_rt.prof.ds_PartyListTop != 0)
                        ? int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartyListTop)))
                        : 0;
        int max_vis = is_md ? 5 : 7;
        int hp_fpx = std::max(10, 5 * scale_factor + scale_factor / 2);
        int micro_px = std::max(9, 4 * scale_factor + scale_factor / 2);
        uint8_t paper_r = 192, paper_g = 160, paper_b = 64;
        GetPalRgb(vga_pal_rgba, paper_pal, paper_r, paper_g, paper_b);

        for (int i = first; i < party_sz && (i - first) < max_vis; ++i) {
            int row = i - first;
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
            uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
            uint8_t max_hp = ComputeNpcMaxHp(npc);
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
            uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
            bool dead = (nst & 0x10) != 0;
            StatusBadgeSpec badge = GetPrimaryNpcStatusBadge(npc, nst, ost);

            /* 1. Cover old low-res VGA HP digits and render crisp high-res "HP/MaxHP" right-aligned */
            int hp_vx0 = is_md ? 274 : 280;
            int hp_vx1 = is_md ? 308 : 311;
            int hp_vy0 = is_md ? (16 + row * 24) : (8 + row * 16);
            int hp_vh  = 8;
            int hx0 = int(hp_vx0 * sx);
            int hy0 = int(hp_vy0 * sy);
            int hw  = int((hp_vx1 - hp_vx0) * sx);
            int hh  = int(hp_vh * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, hx0, hy0, hw, hh, paper_r, paper_g, paper_b, rs, gs, bs);

            int eff_hp = dead ? 0 : std::min<int>(hp, max_hp);
            int pct = (max_hp > 0) ? ((eff_hp * 100) / int(max_hp)) : 0;
            uint8_t hr = 32, hg = 22, hb = 12;
            if (dead || hp < 10 || pct < 30) { hr = 186; hg = 26; hb = 24; }
            else if (nst & 0x08) { hr = 18; hg = 122; hb = 34; }
            else if (is_md && (nst & 0x01)) { hr = 24; hg = 92; hb = 166; }
            else if ((ost & 0x80) && npc != 1) { hr = 34; hg = 66; hb = 136; }
            char hpbuf[24];
            snprintf(hpbuf, sizeof(hpbuf), "%d/%d", int(hp), int(max_hp));
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, hx0, hy0, hw, hh,
                                  hp_fpx, hpbuf, 2, hr, hg, hb, rs, gs, bs);
            RestoreMouseCursorOverRect32(
                out_base, out_w, out_h, out_pitch,
                hx0, hy0, hx0 + hw, hy0 + hh,
                paper_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
                vga_pal_rgba, rs, gs, bs);

            /* 2. Lower strip: full-width HP bar when healthy, or HP bar + colored status badge */
            int bar_vx0 = is_md ? 192 : 208;
            int row_vx1 = is_md ? 308 : 311;
            int bar_vy0 = is_md ? (25 + row * 24) : (17 + row * 16);
            int bar_vh  = is_md ? 5 : 4;
            int badge_vw = badge.label ? 28 : 0;
            int bar_vw = (row_vx1 - bar_vx0) - (badge.label ? (badge_vw + 3) : 0);

            int bx0 = int(bar_vx0 * sx);
            int by0 = int(bar_vy0 * sy);
            int bw  = std::max(24, int(bar_vw * sx));
            int bh  = std::max(5, int(bar_vh * sy));

            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, 42, 34, 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, 1, 24, 18, 12, rs, gs, bs);

            int fill_w = (max_hp > 0) ? (((bw - 2) * eff_hp) / int(max_hp)) : 0;
            if (eff_hp > 0 && fill_w < 2) fill_w = 2;
            if (fill_w > 0 && bh > 2) {
                uint8_t fr = (pct >= 60) ? 56 : ((pct >= 30) ? 228 : 216);
                uint8_t fg = (pct >= 60) ? 178 : ((pct >= 30) ? 166 : 58);
                uint8_t fb = (pct >= 60) ? 74 : ((pct >= 30) ? 42 : 50);
                FillRect32(out_base, out_w, out_h, out_pitch, bx0 + 1, by0 + 1, fill_w, bh - 2, fr, fg, fb, rs, gs, bs);
                if (bh >= 6) {
                    FillRect32(out_base, out_w, out_h, out_pitch, bx0 + 1, by0 + 1, fill_w, 1,
                               uint8_t(std::min(255, int(fr) + 40)),
                               uint8_t(std::min(255, int(fg) + 40)),
                               uint8_t(std::min(255, int(fb) + 36)), rs, gs, bs);
                }
            }

            int restore_x1 = bx0 + bw;
            int restore_y0 = by0;
            int restore_y1 = by0 + bh;
            if (badge.label) {
                int tx0 = int((row_vx1 - badge_vw) * sx);
                int tw  = int(badge_vw * sx);
                int ty0 = int((bar_vy0 - 1) * sy);
                int th  = std::max(bh + 2, int((bar_vh + 2) * sy));
                FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th,
                           badge.bg_r, badge.bg_g, badge.bg_b, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th, 1,
                                 28, 20, 14, rs, gs, bs);
                DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th,
                                       micro_px, badge.label,
                                       badge.fg_r, badge.fg_g, badge.fg_b, rs, gs, bs);
                restore_x1 = tx0 + tw;
                restore_y0 = ty0;
                restore_y1 = ty0 + th;
            }

            RestoreMouseCursorOverRect32(
                out_base, out_w, out_h, out_pitch,
                bx0, restore_y0, restore_x1, restore_y1,
                paper_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
                vga_pal_rgba, rs, gs, bs);
        }
    } else if (status_disp == 0x92 && g_rt.prof.ds_WeightEquip != 0 && g_rt.prof.ds_WeightInven != 0) {
        /* Inventory View: sleek Carry Weight Bar cleanly placed under the 4x4 grid (x=248..311, y=96..101) */
        bool in_dream = (is_md && g_rt.prof.ds_GameFlags != 0 &&
                         (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u) != 0);
        if (in_dream) return;
        int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
        if (st_mem < 0 || st_mem >= 8) return;
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + st_mem)));
        int str_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc))));
        int max_st = std::max(1, str_v * 2);
        int w_eq = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_WeightEquip))));
        int w_inv = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_WeightInven))));
        int cur_st = (std::max(0, w_eq + w_inv) + 5) / 10;
        int pct = (cur_st * 100) / max_st;

        int rx0 = int(248 * sx);
        int ry0 = int(96 * sy);
        int rw  = int(64 * sx);
        int rh  = std::max(6, int(5 * sy));
        FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, 40, 32, 22, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, 1, 24, 18, 12, rs, gs, bs);
        int clamped = std::min(cur_st, max_st);
        int fw = ((rw - 2) * clamped) / max_st;
        if (cur_st > 0 && fw < 2) fw = 2;
        if (fw > 0 && rh > 2) {
            uint8_t fr = (pct >= 95) ? 216 : ((pct >= 75) ? 226 : 64);
            uint8_t fg = (pct >= 95) ? 58  : ((pct >= 75) ? 168 : 174);
            uint8_t fb = (pct >= 95) ? 52  : ((pct >= 75) ? 44  : 86);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0 + 1, ry0 + 1, fw, rh - 2, fr, fg, fb, rs, gs, bs);
        }
        char wbuf[32];
        snprintf(wbuf, sizeof(wbuf), "負重 %d/%d", cur_st, max_st);
        int micro_px = std::max(8, 4 * scale_factor);
        DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                               micro_px, wbuf, 250, 244, 222, rs, gs, bs);
        RestoreMouseCursorOverRect32(
            out_base, out_w, out_h, out_pitch,
            rx0, ry0, rx0 + rw, ry0 + rh,
            paper_pal, vga_src_8bpp, vga_w, vga_h, vga_pitch,
            vga_pal_rgba, rs, gs, bs);
    }
}

/* ============================================================================
 * 8C. Enemy Floating HP Bars & Floating Damage/Heal Popups (SE / MD)
 * ============================================================================ */

bool IsMapTileVisibleInVga(
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba, int tile_vx0, int tile_vy0) {
    if (!vga_src_8bpp || !vga_pal_rgba) return true;
    static const int kSampleOfs[4] = {3, 6, 10, 13};
    int bright_hits = 0;
    for (int sy_o : kSampleOfs) {
        int vy = tile_vy0 + sy_o;
        if (vy < 16 || vy > 159) continue;
        for (int sx_o : kSampleOfs) {
            int vx = tile_vx0 + sx_o;
            if (vx < 8 || vx > 167) continue;
            uint8_t r = 0, g = 0, b = 0;
            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba, vx, vy, r, g, b);
            if (int(r) + int(g) + int(b) >= 24) {
                if (++bright_hits >= 2) return true;
            }
        }
    }
    return false;
}

void DrawOutlinedUtf8TextClipped32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int center_x, int baseline_y,
    int clip_x0, int clip_y0, int clip_x1, int clip_y1,
    int font_px, const char *utf8,
    uint8_t fg_r, uint8_t fg_g, uint8_t fg_b, uint8_t master_alpha,
    int outline_px,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!utf8 || !utf8[0] || master_alpha == 0) return;
    std::vector<uint32_t> cps;
    if (!DecodeUtf8Strict(utf8, cps) || cps.empty()) return;
    int total_w = 0;
    for (uint32_t cp : cps) total_w += g_rt.font.GetGlyph(font_px, cp).advance_px;
    int start_x = center_x - total_w / 2;
    if (start_x < clip_x0 + 2) start_x = clip_x0 + 2;
    if (start_x + total_w > clip_x1 - 2) start_x = std::max(clip_x0 + 2, clip_x1 - 2 - total_w);

    auto draw_pass = [&](int ox, int oy, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha_scale) {
        int pen_x = start_x + ox;
        int by = baseline_y + oy;
        for (uint32_t cp : cps) {
            const CachedGlyph &cg = g_rt.font.GetGlyph(font_px, cp);
            if (!cg.valid) continue;
            int gx0 = pen_x + cg.left;
            int gy0 = by - cg.top;
            for (int row = 0; row < cg.height; ++row) {
                int dy = gy0 + row;
                if (dy < clip_y0 || dy >= clip_y1 || dy < 0 || dy >= int(out_h)) continue;
                uint8_t *dst_row = out_base + size_t(dy) * out_pitch;
                const uint8_t *src_row = cg.alpha.data() + size_t(row) * size_t(cg.width);
                for (int col = 0; col < cg.width; ++col) {
                    int dx = gx0 + col;
                    if (dx < clip_x0 || dx >= clip_x1 || dx < 0 || dx >= int(out_w)) continue;
                    uint8_t a = src_row[col];
                    if (a > 0) {
                        uint8_t eff_a = uint8_t((uint32_t(a) * uint32_t(alpha_scale)) / 255u);
                        if (eff_a > 0) {
                            BlendPixel32(dst_row + size_t(dx) * 4, r, g, b, eff_a, rs, gs, bs);
                        }
                    }
                }
            }
            pen_x += cg.advance_px;
        }
    };

    uint8_t shadow_a = uint8_t((uint32_t(master_alpha) * 235u) / 255u);
    int o = std::max(1, outline_px);
    draw_pass(-o,  0, 12, 8, 8, shadow_a);
    draw_pass( o,  0, 12, 8, 8, shadow_a);
    draw_pass( 0, -o, 12, 8, 8, shadow_a);
    draw_pass( 0,  o, 12, 8, 8, shadow_a);
    draw_pass( o,  o,  8, 6, 6, shadow_a);
    draw_pass( 0,  0, fg_r, fg_g, fg_b, master_alpha);
}

void WOU_ZH_TickAndDrawCombatHud32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    const uint8_t *vga_src_8bpp, Bitu vga_w, Bitu vga_h, Bitu vga_pitch,
    const uint8_t *vga_pal_rgba,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_rt.combat_hud_enabled || !g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) {
        return;
    }

    int64_t now_ms = U7NowMs();
    auto &ch = g_rt.combat_hud;
    const bool is_md = (g_rt.prof.game_id == "md");

    /* Check whether map viewport is actually visible (not title fade / black screen / conversation / full modal) */
    bool in_conv = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0);
    bool win2_blocking = (g_rt.win[2].active && ReadCurrentClip().win_idx == 2);
    bool ui_blocking = g_rt.esc_menu.IsOpen() || g_rt.cont_modal.open || g_rt.trade_modal.open;
    bool allow_draw = !in_conv && !win2_blocking && !ui_blocking;

    if (allow_draw) {
        bool screen_lit = false;
        static const int kProbeX[3] = {206, 88, 40};
        static const int kProbeY[3] = {10, 88, 48};
        for (int k = 0; k < 3; ++k) {
            uint8_t pr = 0, pg = 0, pb = 0;
            SampleVgaRgbAtVirtual(vga_src_8bpp, vga_w, vga_h, vga_pitch, vga_pal_rgba,
                                  kProbeX[k], kProbeY[k], pr, pg, pb);
            if (int(pr) + int(pg) + int(pb) >= 48) { screen_lit = true; break; }
        }
        if (!screen_lit) allow_draw = false;
    }

    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ))) & 0x0F;
    bool in_combat = (g_rt.prof.ds_InCombat != 0 &&
                      mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0);

    int mask = (map_z == 0) ? 0x3FF : 0xFF;
    int half = (mask + 1) >> 1;
    auto wrapped_delta = [&](int a, int b) -> int {
        int d = (a - b) & mask;
        if (d >= half) d -= (mask + 1);
        return d;
    };

    /* Plane switch or sudden teleport / save load -> re-sync silently without bogus popups */
    if (ch.last_map_z != map_z) {
        ch.Reset(now_ms + 500);
        ch.last_map_x = map_x;
        ch.last_map_y = map_y;
        ch.last_map_z = map_z;
    } else if (ch.last_map_x >= 0) {
        int jx = std::abs(wrapped_delta(map_x, ch.last_map_x));
        int jy = std::abs(wrapped_delta(map_y, ch.last_map_y));
        if (jx > 16 || jy > 16) {
            ch.Reset(now_ms + 500);
            ch.last_map_z = map_z;
        }
    }
    ch.last_map_x = map_x;
    ch.last_map_y = map_y;

    /* Cache party membership bitset */
    bool in_party[256] = {};
    int party_sz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (party_sz > 16) party_sz = 16;
    for (int p = 0; p < party_sz; ++p) {
        uint8_t pn = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + p)));
        in_party[pn] = true;
    }

    auto spawn_popup = [&](int16_t wx, int16_t wy, uint8_t wz, int16_t delta,
                           bool is_party, bool is_kill, const std::string &txt,
                           uint8_t r, uint8_t g, uint8_t b, int dur_ms) {
        /* Stagger slightly if another fresh popup was recently spawned on the same tile */
        int same_cnt = 0;
        for (const auto &ep : ch.popups) {
            if (ep.world_z == wz && ep.world_x == wx && ep.world_y == wy &&
                (now_ms - ep.start_ms) < 420) {
                same_cnt++;
            }
        }
        RuntimeState::FloatingHpPopup fp;
        fp.world_x = wx;
        fp.world_y = wy;
        fp.world_z = wz;
        fp.delta = delta;
        fp.is_party = is_party;
        fp.is_kill = is_kill;
        fp.text = txt;
        fp.r = r;
        fp.g = g;
        fp.b = b;
        fp.start_ms = now_ms;
        fp.duration_ms = dur_ms;
        static const int kStagX[4] = {0, 6, -6, 3};
        fp.stagger_vpx = kStagX[same_cnt & 3];
        fp.stagger_vpy = same_cnt * 7;
        if (ch.popups.size() >= 48) ch.popups.erase(ch.popups.begin());
        ch.popups.push_back(std::move(fp));
    };

    int start_npc = (is_md && g_rt.prof.ds_GameFlags != 0 &&
                     (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u) != 0)
                        ? 0
                        : 1;

    /* Determine hovered map tile so hovered enemies always show numeric HP/MaxHP */
    int hov_wx = -1, hov_wy = -1;
    if (allow_draw && U7IsInMapView(g_rt.u7.cur_vx, g_rt.u7.cur_vy)) {
        hov_wx = ((g_rt.u7.cur_vx >> 4) + int(map_x) - 5) & mask;
        hov_wy = ((g_rt.u7.cur_vy >> 4) + int(map_y) - 5) & mask;
    }

    struct VisibleBar {
        uint8_t npc = 0;
        bool is_party = false;
        bool is_hostile = false;
        bool is_hovered = false;
        uint8_t hp = 0;
        uint8_t max_hp = 1;
        uint8_t ghost_hp = 0;
        int64_t ghost_start_ms = 0;
        uint8_t nst = 0;
        uint8_t ost = 0;
        int svx0 = 0;
        int svx1 = 0;
        int svy0 = 0;
        int svy1 = 0;
        bool double_h = false;
    };
    std::vector<VisibleBar> bars;
    bars.reserve(24);

    for (int i = start_npc; i < 256; ++i) {
        auto &tr = ch.npc[i];
        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + i * 2)));
        uint16_t obj_type = shape & 0x3FFu;
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + i)));
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + i)));
        uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + i)));
        bool is_party = in_party[i];
        bool dead = ((nst & 0x10u) != 0);
        bool on_map = (obj_type != 0 && (ost & 0x18u) == 0 && (ost & 0x02u) == 0);

        PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + i * 3));
        uint8_t b0 = mem_readb(pos_pt + 0);
        uint8_t b1 = mem_readb(pos_pt + 1);
        uint8_t b2 = mem_readb(pos_pt + 2);
        int ox = (int(b0) | (int(b1) << 8)) & mask;
        int oy = ((int(b1) | (int(b2) << 8)) >> 2) & mask;
        int oz = (b2 >> 4) & 0x0F;

        int dx = wrapped_delta(ox, map_x);
        int dy = wrapped_delta(oy, map_y);
        uint8_t tf1 = 0, tf2 = 0;
        if (on_map && oz == map_z && dx >= -5 && dx <= 6 && dy >= -4 && dy <= 5) {
            ReadGuestObjTileFlags(int16_t(i), tf1, tf2);
        }
        bool double_h = ((tf1 & 0x80u) != 0);
        bool double_v = ((tf1 & 0x40u) != 0);

        int svx0 = (dx + 5) * 16 - (double_h ? 16 : 0);
        int svx1 = (dx + 5) * 16 + 16;
        int svy0 = (dy + 5) * 16 - (double_v ? 16 : 0);
        int svy1 = (dy + 5) * 16 + 16;

        bool in_view_rect = (on_map && oz == map_z &&
                             svx1 > 8 && svx0 < 168 && svy1 > 16 && svy0 < 160);
        bool cur_visible = false;
        if (in_view_rect && allow_draw) {
            cur_visible = IsMapTileVisibleInVga(vga_src_8bpp, vga_w, vga_h, vga_pitch,
                                                vga_pal_rgba, (dx + 5) * 16, (dy + 5) * 16);
            if (!cur_visible && double_h) {
                cur_visible = IsMapTileVisibleInVga(vga_src_8bpp, vga_w, vga_h, vga_pitch,
                                                    vga_pal_rgba, (dx + 4) * 16, (dy + 5) * 16);
            }
            if (!cur_visible && double_v) {
                cur_visible = IsMapTileVisibleInVga(vga_src_8bpp, vga_w, vga_h, vga_pitch,
                                                    vga_pal_rgba, (dx + 5) * 16, (dy + 4) * 16);
            }
        }

        /* ---- Delta & Status Change Detection ---- */
        if (tr.valid && now_ms >= ch.suppress_until_ms && allow_draw) {
            bool was_dead = ((tr.last_nst & 0x10u) != 0);
            bool same_plane = (tr.last_z == uint8_t(map_z));
            int move_dist = std::abs(wrapped_delta(ox, tr.last_x)) + std::abs(wrapped_delta(oy, tr.last_y));

            if (!was_dead && tr.last_hp > 0 && same_plane &&
                (dead || hp == 0 || (!on_map && tr.last_visible && (tr.last_nst & 0x20u) != 0 &&
                                     std::abs(wrapped_delta(tr.last_x, map_x)) <= 5 &&
                                     std::abs(wrapped_delta(tr.last_y, map_y)) <= 4))) {
                if (tr.last_visible || cur_visible) {
                    int dmg = int(tr.last_hp);
                    int16_t px = on_map ? int16_t(ox) : tr.last_x;
                    int16_t py = on_map ? int16_t(oy) : tr.last_y;
                    char buf[32];
                    if (is_party) {
                        snprintf(buf, sizeof(buf), "-%d 倒下", dmg);
                        spawn_popup(px, py, uint8_t(map_z), int16_t(-dmg), true, true,
                                    buf, 255, 84, 96, 1600);
                    } else {
                        snprintf(buf, sizeof(buf), "-%d 擊倒", dmg);
                        spawn_popup(px, py, uint8_t(map_z), int16_t(-dmg), false, true,
                                    buf, 255, 214, 78, 1550);
                    }
                    tr.ghost_hp = tr.last_hp;
                    tr.ghost_start_ms = now_ms;
                    tr.last_hurt_ms = now_ms;
                }
            } else if (!was_dead && !dead && on_map && oz == map_z &&
                       (is_party || tr.last_type == obj_type) && move_dist <= 5) {
                int delta = int(hp) - int(tr.last_hp);
                if (delta != 0 && (cur_visible || tr.last_visible)) {
                    char buf[24];
                    if (delta < 0) {
                        snprintf(buf, sizeof(buf), "%d", delta);
                        uint8_t cr = 255, cg = 88, cb = 72;
                        if (is_party) {
                            cr = 255; cg = 76; cb = 112;
                        } else if (-delta >= 25) {
                            cr = 255; cg = 204; cb = 64; /* Heavy hit */
                        }
                        spawn_popup(int16_t(ox), int16_t(oy), uint8_t(oz), int16_t(delta),
                                    is_party, false, buf, cr, cg, cb, 1350);
                        if (now_ms - tr.ghost_start_ms > 500 || tr.ghost_hp < tr.last_hp) {
                            tr.ghost_hp = tr.last_hp;
                        }
                        tr.ghost_start_ms = now_ms;
                        tr.last_hurt_ms = now_ms;
                    } else {
                        snprintf(buf, sizeof(buf), "+%d", delta);
                        spawn_popup(int16_t(ox), int16_t(oy), uint8_t(oz), int16_t(delta),
                                    is_party, false, buf, 86, 248, 128, 1300);
                        tr.last_hurt_ms = now_ms;
                    }
                }
                /* Newly inflicted combat status popups */
                if (cur_visible) {
                    if ((nst & 0x08u) && !(tr.last_nst & 0x08u)) {
                        spawn_popup(int16_t(ox), int16_t(oy), uint8_t(oz), 0, is_party, false,
                                    "中毒", 118, 244, 126, 1250);
                    } else if ((nst & 0x04u) && !(tr.last_nst & 0x04u)) {
                        spawn_popup(int16_t(ox), int16_t(oy), uint8_t(oz), 0, is_party, false,
                                    "昏睡", 176, 198, 255, 1250);
                    } else if ((nst & 0x02u) && !(tr.last_nst & 0x02u)) {
                        spawn_popup(int16_t(ox), int16_t(oy), uint8_t(oz), 0, is_party, false,
                                    "麻痺", 234, 148, 255, 1250);
                    }
                }
            }
        }

        /* ---- Update Per-NPC Snapshot ---- */
        if (!on_map || dead || hp == 0) {
            if (dead || hp == 0) {
                tr.valid = true;
                tr.last_hp = 0;
                tr.last_nst = nst;
                tr.last_visible = false;
            } else {
                tr.valid = false;
            }
            continue;
        }

        bool same_actor = (tr.valid && !(tr.last_nst & 0x10u) &&
                           (is_party || tr.last_type == obj_type) &&
                           tr.last_z == uint8_t(oz) &&
                           std::abs(wrapped_delta(ox, tr.last_x)) <= 6 &&
                           std::abs(wrapped_delta(oy, tr.last_y)) <= 6);
        if (!same_actor) {
            uint8_t base_max = ComputeNpcDisplayMaxHp(uint8_t(i), is_party, obj_type);
            tr.peak_hp = uint8_t(std::max<int>(hp, base_max));
            tr.ghost_hp = hp;
            tr.ghost_start_ms = 0;
            tr.last_hurt_ms = 0;
        } else {
            if (is_party) {
                tr.peak_hp = ComputeNpcMaxHp(uint8_t(i));
            } else if (hp > tr.peak_hp) {
                tr.peak_hp = hp;
            }
            if (tr.peak_hp == 0) tr.peak_hp = std::max<uint8_t>(1, hp);
        }
        tr.valid = true;
        tr.last_hp = hp;
        tr.last_type = obj_type;
        tr.last_nst = nst;
        tr.last_x = int16_t(ox);
        tr.last_y = int16_t(oy);
        tr.last_z = uint8_t(oz);
        tr.last_visible = cur_visible;

        if (!allow_draw || !cur_visible) continue;

        bool is_hostile = ((nst & 0x20u) != 0);
        bool recently_changed = (tr.last_hurt_ms > 0 && (now_ms - tr.last_hurt_ms) < 2800);
        bool show_bar = false;
        if (!is_party && is_hostile) {
            show_bar = true; /* Always show crisp HP bar on visible hostile enemies */
        } else if (!is_party && (recently_changed || (in_combat && hp < tr.peak_hp))) {
            show_bar = true; /* Show bar on damaged neutral NPCs during combat / after hit */
        } else if (is_party && recently_changed) {
            show_bar = true; /* Brief 2.8s mini-bar on party member when hit/healed */
        }

        if (show_bar) {
            bool hov = (hov_wx >= 0 &&
                        ((ox == hov_wx && oy == hov_wy) ||
                         (double_h && ((ox - 1) & mask) == hov_wx && oy == hov_wy) ||
                         (double_v && ox == hov_wx && ((oy - 1) & mask) == hov_wy) ||
                         (double_h && double_v && ((ox - 1) & mask) == hov_wx && ((oy - 1) & mask) == hov_wy)));
            VisibleBar vb;
            vb.npc = uint8_t(i);
            vb.is_party = is_party;
            vb.is_hostile = is_hostile;
            vb.is_hovered = hov;
            vb.hp = hp;
            vb.max_hp = std::max<uint8_t>(1, std::max(tr.peak_hp, hp));
            vb.ghost_hp = tr.ghost_hp;
            vb.ghost_start_ms = tr.ghost_start_ms;
            vb.nst = nst;
            vb.ost = ost;
            vb.svx0 = svx0;
            vb.svx1 = svx1;
            vb.svy0 = svy0;
            vb.svy1 = svy1;
            vb.double_h = double_h;
            bars.push_back(vb);
        }
    }

    /* Prune expired popups even when drawing is paused */
    ch.popups.erase(
        std::remove_if(ch.popups.begin(), ch.popups.end(),
                       [&](const RuntimeState::FloatingHpPopup &p) {
                           return (now_ms - p.start_ms) >= p.duration_ms || p.world_z != uint8_t(map_z);
                       }),
        ch.popups.end());

    if (!allow_draw) return;

    const int vp_x0 = int(8 * sx);
    const int vp_y0 = int(16 * sy);
    const int vp_x1 = int(168 * sx);
    const int vp_y1 = int(160 * sy);

    auto fill_clipped = [&](int x0, int y0, int w, int h,
                            uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        int cx0 = std::max(vp_x0, x0);
        int cy0 = std::max(vp_y0, y0);
        int cx1 = std::min(vp_x1, x0 + w);
        int cy1 = std::min(vp_y1, y0 + h);
        if (cx0 < cx1 && cy0 < cy1) {
            if (a >= 255) {
                FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy0, cx1 - cx0, cy1 - cy0, r, g, b, rs, gs, bs);
            } else {
                FillRectAlpha32(out_base, out_w, out_h, out_pitch, cx0, cy0, cx1 - cx0, cy1 - cy0, r, g, b, a, rs, gs, bs);
            }
        }
    };

    /* ---- 1. Draw Enemy / Active Combat Floating HP Bars ---- */
    int hp_num_fpx = std::max(9, 4 * scale_factor);
    for (const auto &vb : bars) {
        int bar_vw = vb.double_h ? 24 : 15;
        int bar_vh = vb.is_party ? 2 : 3;
        int cx_v = (vb.svx0 + vb.svx1) / 2;
        int bx_v = cx_v - bar_vw / 2;
        if (bx_v < 9) bx_v = 9;
        if (bx_v + bar_vw > 167) bx_v = 167 - bar_vw;

        int by_v = vb.svy0 - 4;
        if (by_v < 17) by_v = std::min(156, vb.svy1 - bar_vh - 1);

        int bx0 = int(bx_v * sx);
        int by0 = int(by_v * sy);
        int bw  = std::max(14, int(bar_vw * sx));
        int bh  = std::max(4, int(bar_vh * sy));

        /* Frame & dark backdrop */
        uint8_t bd_r = vb.is_party ? 40 : (vb.is_hostile ? 168 : 152);
        uint8_t bd_g = vb.is_party ? 104 : (vb.is_hostile ? 48 : 118);
        uint8_t bd_b = vb.is_party ? 54 : (vb.is_hostile ? 44 : 44);
        if (vb.nst & 0x08u) { bd_r = 72; bd_g = 192; bd_b = 82; } /* Poisoned rim */
        fill_clipped(bx0 - 1, by0 - 1, bw + 2, bh + 2, 12, 8, 8, 220);
        fill_clipped(bx0, by0, bw, bh, 32, 20, 20, 232);

        int inner_w = std::max(1, bw - 2);
        int inner_h = std::max(2, bh - 2);

        /* Trailing ghost damage bar (smoothly drains over 460ms) */
        if (vb.ghost_hp > vb.hp && vb.ghost_start_ms > 0) {
            int64_t dt = now_ms - vb.ghost_start_ms;
            if (dt < 460) {
                double frac = 1.0 - double(dt) / 460.0;
                double cur_ghost = double(vb.hp) + double(vb.ghost_hp - vb.hp) * frac;
                int gw = int(std::round(double(inner_w) * std::min<double>(cur_ghost, vb.max_hp) / double(vb.max_hp)));
                if (gw > 0) {
                    fill_clipped(bx0 + 1, by0 + 1, gw, inner_h, 255, 224, 146, 240);
                }
            }
        }

        /* Main HP fill */
        int pct = (int(vb.hp) * 100) / int(vb.max_hp);
        int fw = (inner_w * std::min<int>(vb.hp, vb.max_hp)) / int(vb.max_hp);
        if (vb.hp > 0 && fw < 2) fw = 2;
        uint8_t fr = 216, fg = 48, fb = 46;
        if (vb.is_party) {
            fr = (pct >= 60) ? 56 : ((pct >= 30) ? 232 : 220);
            fg = (pct >= 60) ? 196 : ((pct >= 30) ? 174 : 62);
            fb = (pct >= 60) ? 84 : ((pct >= 30) ? 46 : 56);
        } else if (vb.is_hostile) {
            if (pct <= 30) { fr = 248; fg = 92; fb = 38; }
            else { fr = 218; fg = 48; fb = 46; }
        } else {
            fr = 228; fg = 178; fb = 56;
        }
        if (fw > 0) {
            fill_clipped(bx0 + 1, by0 + 1, fw, inner_h, fr, fg, fb, 255);
            if (inner_h >= 4) {
                fill_clipped(bx0 + 1, by0 + 1, fw, 1,
                             uint8_t(std::min(255, int(fr) + 46)),
                             uint8_t(std::min(255, int(fg) + 48)),
                             uint8_t(std::min(255, int(fb) + 40)), 255);
            }
        }
        /* Crisp 1px top/bottom/side rim */
        fill_clipped(bx0, by0, bw, 1, bd_r, bd_g, bd_b, 210);
        fill_clipped(bx0, by0 + bh - 1, bw, 1, bd_r, bd_g, bd_b, 210);
        fill_clipped(bx0, by0, 1, bh, bd_r, bd_g, bd_b, 210);
        fill_clipped(bx0 + bw - 1, by0, 1, bh, bd_r, bd_g, bd_b, 210);

        /* Numeric HP readout right above bar when enemy is damaged, hovered, or in active combat */
        bool show_num = (!vb.is_party && (vb.hp < vb.max_hp || vb.is_hovered || in_combat));
        if (show_num) {
            char hp_txt[24];
            snprintf(hp_txt, sizeof(hp_txt), "%d/%d", int(vb.hp), int(vb.max_hp));
            int num_base_y = by0 - std::max(2, scale_factor / 2);
            if (num_base_y - hp_num_fpx < vp_y0 + 1) {
                num_base_y = by0 + bh + hp_num_fpx;
            }
            uint8_t tr_c = (pct <= 30) ? 255 : 252;
            uint8_t tg_c = (pct <= 30) ? 186 : 238;
            uint8_t tb_c = (pct <= 30) ? 148 : 226;
            DrawOutlinedUtf8TextClipped32(
                out_base, out_w, out_h, out_pitch,
                bx0 + bw / 2, num_base_y,
                vp_x0, vp_y0, vp_x1, vp_y1,
                hp_num_fpx, hp_txt, tr_c, tg_c, tb_c, 245,
                std::max(1, scale_factor / 3), rs, gs, bs);
        }
    }

    /* ---- 2. Draw Floating Damage / Heal / Status Popups ---- */
    int pop_fpx = std::max(12, 6 * scale_factor);
    int kill_fpx = std::max(13, 6 * scale_factor + scale_factor);
    for (const auto &fp : ch.popups) {
        int64_t elapsed = now_ms - fp.start_ms;
        if (elapsed < 0 || elapsed >= fp.duration_ms) continue;
        int dx = wrapped_delta(fp.world_x, map_x);
        int dy = wrapped_delta(fp.world_y, map_y);
        if (dx < -6 || dx > 6 || dy < -5 || dy > 5) continue;

        double t = double(elapsed) / double(fp.duration_ms);
        double ease = 1.0 - (1.0 - t) * (1.0 - t); /* Smooth ease-out rise */
        double rise_vpx = 20.0 * ease;
        uint8_t alpha = (t < 0.65) ? 255 : uint8_t(std::max(0.0, 255.0 * (1.0 - (t - 0.65) / 0.35)));
        if (alpha == 0) continue;

        int cx = int(((dx + 5) * 16 + 8 + fp.stagger_vpx) * sx);
        int by = int(((dy + 5) * 16 + 2 - fp.stagger_vpy - rise_vpx) * sy);
        int use_fpx = fp.is_kill ? kill_fpx : pop_fpx;

        DrawOutlinedUtf8TextClipped32(
            out_base, out_w, out_h, out_pitch,
            cx, by,
            vp_x0, vp_y0, vp_x1, vp_y1,
            use_fpx, fp.text.c_str(),
            fp.r, fp.g, fp.b, alpha,
            std::max(1, scale_factor / 2), rs, gs, bs);
    }
}

int PickEquipSlotAtVirtual(int vx, int vy) {
    if (vx >= 208 && vx < 224 && vy >= 16 && vy < 32) return 0; /* head */
    if (vx >= 184 && vx < 200 && vy >= 24 && vy < 72) return ((vy - 24) >> 4) + 1; /* 1=neck, 2=RH, 3=Rring */
    if (vx >= 232 && vx < 248 && vy >= 24 && vy < 72) return ((vy - 24) >> 4) + 4; /* 4=chest, 5=LH, 6=Lring */
    if (vx >= 208 && vx < 224 && vy >= 64 && vy < 96) return 7; /* feet */
    return -1;
}

int16_t FindTopHoverObjAtWorldTile(int wx, int wy, int wz) {
    if (g_rt.dgroup_seg == 0) return -1;
    const bool is_md = (g_rt.prof.game_id == "md");

    /* 1. Highest priority: living NPCs (including Avatar / party members) standing at (wx, wy, wz) */
    int16_t dead_npc = -1;
    int start_npc = (is_md && g_rt.prof.ds_GameFlags != 0 &&
                     (mem_readd(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_GameFlags)) & 0x10u) != 0)
                        ? 0
                        : 1;
    for (int i = start_npc; i < 256; ++i) {
        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + i * 2)));
        if ((shape & 0x3FF) == 0) continue;
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + i)));
        if ((ost & 0x18) != 0 || (ost & 0x02) != 0) continue; /* not on map or invisible */
        PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + i * 3));
        uint8_t b0 = mem_readb(pos_pt + 0);
        uint8_t b1 = mem_readb(pos_pt + 1);
        uint8_t b2 = mem_readb(pos_pt + 2);
        int ox = (int(b0) | (int(b1) << 8)) & 0x3FF;
        int oy = ((int(b1) | (int(b2) << 8)) >> 2) & 0x3FF;
        int oz = (b2 >> 4) & 0x0F;
        if (ox == wx && oy == wy && oz == wz) {
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + i)));
            if ((nst & 0x10) == 0) return int16_t(i); /* living NPC wins immediately */
            dead_npc = int16_t(i);
        }
    }

    /* 2. Exact COMBAT_GetTargetAt + FindLoc/NextLoc order:
     *    checks (wx, wy), (wx+1, wy) [DoubleH], (wx, wy+1) [DoubleV], (wx+1, wy+1) [DoubleH|DoubleV],
     *    skips invisible & IsTileIg (TileFlag2 & 0x10), returns FIRST non-ignored visible object
     *    (falling back to first visible object only if all are ignored — exact game SelectionObj!). */
    int16_t first_non_ig = -1;
    int16_t first_any = -1;
    if (g_rt.prof.ds_MapObjPtr != 0 && g_rt.prof.ds_Link != 0 &&
        g_rt.prof.ds_AreaX != 0 && g_rt.prof.ds_AreaY != 0) {
        int mask = (wz == 0) ? 0x3FF : 0xFF;
        int16_t area_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_AreaX)));
        int16_t area_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_AreaY)));
        static const int kDx[4] = {0, 1, 0, 1};
        static const int kDy[4] = {0, 0, 1, 1};
        static const uint8_t kReqTf1[4] = {0x00, 0x80, 0x40, 0xC0};

        for (int pass = 0; pass < 4 && first_non_ig < 0; ++pass) {
            int cx = (wx + kDx[pass]) & mask;
            int cy = (wy + kDy[pass]) & mask;
            int rel_x = (cx - int(area_x)) & mask;
            int rel_y = (cy - int(area_y)) & mask;
            if (rel_x < 0 || rel_x >= 40 || rel_y < 0 || rel_y >= 40) continue;

            int16_t obj = int16_t(mem_readw(PhysMake(
                g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_MapObjPtr + (rel_y * 40 + rel_x) * 2))));
            int guard = 0;
            while (obj >= 0 && obj < 2048 && guard++ < 64) {
                uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + obj)));
                if ((ost & 0x18u) == 0) {
                    PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + obj * 3));
                    uint8_t b0 = mem_readb(pos_pt + 0);
                    uint8_t b1 = mem_readb(pos_pt + 1);
                    uint8_t b2 = mem_readb(pos_pt + 2);
                    int ox = (int(b0) | (int(b1) << 8)) & mask;
                    int oy = ((int(b1) | (int(b2) << 8)) >> 2) & mask;
                    int oz = (b2 >> 4) & 0x0F;
                    if (ox != cx || oy != cy) break;
                    if (oz == wz && (ost & 0x02u) == 0) {
                        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2)));
                        if ((shape & 0x3FFu) != 0) {
                            uint8_t tf1 = 0, tf2 = 0;
                            ReadGuestObjTileFlags(obj, tf1, tf2);
                            if ((tf1 & kReqTf1[pass]) == kReqTf1[pass]) {
                                if (first_any < 0) first_any = obj;
                                if ((tf2 & 0x10u) == 0) {
                                    first_non_ig = obj;
                                    break;
                                }
                            }
                        }
                    }
                }
                int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + obj * 2))));
                if (nxt == obj) break;
                obj = nxt;
            }
        }
    }
    int16_t picked = (first_non_ig >= 0) ? first_non_ig : first_any;
    return (picked >= 0) ? picked : dead_npc;
}

std::string BuildItemStatsSummaryZh(int16_t item_obj, int16_t owner_npc, bool include_name = true);

void WOU_ZH_DrawHoverTooltip32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    /* Also render transient HUD toast banner (e.g. after multi-slot save/load completes) */
    if (g_rt.hud_toast_frames > 0) {
        g_rt.hud_toast_frames--;
        if (!g_rt.hud_toast_msg.empty() && !g_rt.esc_menu.IsOpen()) {
            int fpx = std::max(12, 6 * scale_factor);
            std::vector<uint32_t> cps;
            if (DecodeUtf8Strict(g_rt.hud_toast_msg, cps) && !cps.empty()) {
                int tw = 0;
                for (uint32_t cp : cps) tw += g_rt.font.GetGlyph(fpx, cp).advance_px;
                int pw = tw + 14 * scale_factor;
                int ph = fpx + 6 * scale_factor;
                int px0 = (int(out_w) - pw) / 2;
                int py0 = 6 * scale_factor;
                FillRectAlpha32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 26, 20, 14, 232, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph,
                                 std::max(1, scale_factor / 2), 226, 186, 92, rs, gs, bs);
                DrawUtf8TextCentered32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph,
                                       fpx, g_rt.hud_toast_msg.c_str(), 255, 244, 198, rs, gs, bs);
            }
        }
        if (g_rt.hud_toast_frames == 0) g_rt.hud_toast_msg.clear();
    }

    if (!g_rt.hover_tooltip_enabled || !g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) {
        return;
    }
    if (g_rt.esc_menu.IsOpen() || g_rt.ctx_menu.open || g_rt.cont_modal.open || g_rt.trade_modal.open ||
        g_rt.u7.lmb_dragging || g_rt.u7.rmb_moving ||
        g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle) {
        g_rt.hover_tip.Reset();
        return;
    }
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0 ||
        (g_rt.win[2].active && ReadCurrentClip().win_idx == 2) ||
        mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0 ||
        mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) == 0) {
        g_rt.hover_tip.Reset();
        return;
    }

    int vx = g_rt.u7.cur_vx;
    int vy = g_rt.u7.cur_vy;
    uint8_t status_disp = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));

    int zone = 0;
    int key = -1;
    std::string title;
    std::string stats_line;
    std::string sub;
    uint8_t accent_r = 224, accent_g = 186, accent_b = 98;
    int st_mem_idx = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
    int psz_cur = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    int16_t panel_npc = (st_mem_idx >= 0 && st_mem_idx < psz_cur && psz_cur <= 8)
                            ? int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + st_mem_idx))))
                            : -1;

    auto append_qty = [&](int16_t obj, std::string &dst) {
        if (obj < 256 || g_rt.prof.ds_Amount == 0) return;
        uint16_t obj_typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FF;
        if (IsStackableObjType(obj_typ)) {
            int qty = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + obj * 2))));
            if (qty > 1) dst += " ×" + std::to_string(qty);
        }
    };

    if (status_disp == 0x92 && vx >= 248 && vx < 312 && vy >= 32 && vy < 96) {
        /* 4x4 Inventory Grid */
        int slot = ((vx - 248) >> 4) + (((vy - 32) >> 4) << 2);
        if (slot >= 0 && slot < 16) {
            int16_t obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_InvenSlotObj + slot * 2))));
            if (obj > 0) {
                title = LookupObjDisplayNameZh(obj);
                if (!title.empty()) {
                    append_qty(obj, title);
                    stats_line = BuildItemStatsSummaryZh(obj, panel_npc, false);
                    zone = 2;
                    key = (slot << 16) | int(obj);
                    if (g_rt.u7_mouse_enabled) {
                        if (g_rt.context_menu_enabled) {
                            sub = "左鍵開啟互動選單 · 拖曳移動／丟棄";
                        } else if (g_rt.u7_dblclick_enabled) {
                            uint16_t ot = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FF;
                            sub = U7IsContainerOrEquippable(ot) ? "雙擊裝備／開啟 · 拖曳移動" : "雙擊使用 · 拖曳移動／丟棄";
                        }
                    }
                }
            }
        }
    } else if (status_disp == 0x92 && g_rt.prof.ds_Equipment != 0 && PickEquipSlotAtVirtual(vx, vy) >= 0) {
        /* 8 Paperdoll Equipment Slots */
        int eslot = PickEquipSlotAtVirtual(vx, vy);
        int16_t obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Equipment + eslot * 2))));
        if (obj > 1) {
            title = LookupObjDisplayNameZh(obj);
            if (!title.empty()) {
                append_qty(obj, title);
                stats_line = BuildItemStatsSummaryZh(obj, panel_npc, false);
                zone = 3;
                key = (eslot << 16) | int(obj);
                sub = std::string("已裝備（") + EquipSlotLabelZh(eslot) + "）";
                if (g_rt.u7_mouse_enabled) {
                    sub += g_rt.context_menu_enabled ? " · 左鍵開啟選單" : " · 雙擊卸下";
                }
            }
        }
    } else if (status_disp == 0x92 && g_rt.prof.ds_InvenOwner != 0 &&
               vx >= 272 && vx < 288 && vy >= 16 && vy < 32) {
        /* Container back-up icon */
        int16_t owner = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InvenOwner)));
        if (owner >= 256) {
            zone = 4;
            key = int(owner);
            title = "返回上一層背包";
            sub = "點擊關閉目前容器";
        }
    } else if (U7IsInMapView(vx, vy)) {
        /* Map View Object / NPC Hover */
        int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
        int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
        int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
        int wx = ((vx >> 4) + int(map_x) - 5) & 0x3FF;
        int wy = ((vy >> 4) + int(map_y) - 5) & 0x3FF;
        int wz = int(map_z) & 0x0F;
        int16_t obj = FindTopHoverObjAtWorldTile(wx, wy, wz);
        if (obj >= 0) {
            bool is_party = false;
            title = LookupObjDisplayNameZh(obj, &is_party);
            if (!title.empty()) {
                zone = 1;
                key = ((wx & 0x3FF) << 12) ^ (wy & 0x3FF) ^ (int(obj) << 22);
                if (obj < 256) {
                    uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + obj)));
                    uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + obj)));
                    uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + obj)));
                    uint8_t mhp = ComputeNpcMaxHp(uint8_t(obj));
                    StatusBadgeSpec st = GetPrimaryNpcStatusBadge(uint8_t(obj), nst, ost);
                    if (nst & 0x10) {
                        sub = "陣亡";
                        accent_r = 196; accent_g = 96; accent_b = 90;
                    } else if (is_party) {
                        char b[64];
                        snprintf(b, sizeof(b), "隊友 · HP %d/%d%s%s",
                                 int(hp), int(mhp), st.label ? " · " : "", st.label ? st.label : "");
                        sub = b;
                        accent_r = 128; accent_g = 224; accent_b = 148;
                    } else if (nst & 0x20) {
                        uint16_t ot = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FFu;
                        uint8_t emax = ComputeNpcDisplayMaxHp(uint8_t(obj), false, ot);
                        if (g_rt.combat_hud.npc[obj].valid && g_rt.combat_hud.npc[obj].peak_hp > emax) {
                            emax = g_rt.combat_hud.npc[obj].peak_hp;
                        }
                        if (hp > emax) emax = hp;
                        char b[64];
                        snprintf(b, sizeof(b), "敵對 · HP %d/%d%s%s",
                                 int(hp), int(emax), st.label ? " · " : "", st.label ? st.label : "");
                        sub = b;
                        accent_r = 242; accent_g = 112; accent_b = 98;
                    } else {
                        sub = g_rt.u7_mouse_enabled
                                  ? (g_rt.context_menu_enabled ? "友善人物 · 左鍵開啟選單" : "友善人物 · 雙擊交談")
                                  : "友善人物";
                        if (st.label) sub += std::string(" · ") + st.label;
                        accent_r = 142; accent_g = 220; accent_b = 246;
                    }
                } else {
                    append_qty(obj, title);
                    uint16_t ot = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FFu;
                    if (GetObjDamagePoints(obj) >= 0 || GetObjArmorPoints(ot) > 0 || GetObjWarmthPoints(ot) > 0 ||
                        ot == 0x86u || ot == 0x144u || (g_rt.prof.game_id == "md" && ot >= 0x49u && ot <= 0x4cu)) {
                        stats_line = BuildItemStatsSummaryZh(obj, -1, false);
                    }
                    if (g_rt.u7_mouse_enabled) {
                        sub = g_rt.context_menu_enabled
                                  ? "左鍵開啟互動選單 · 拖曳拾取／搬移"
                                  : "左鍵察看 · 雙擊使用 · 拖曳拾取";
                    }
                }
            }
        }
    }

    if (zone == 0 || title.empty()) {
        g_rt.hover_tip.last_zone = 0;
        g_rt.hover_tip.last_key = -1;
        return;
    }

    int64_t now_ms = U7NowMs();
    if (zone != g_rt.hover_tip.last_zone || key != g_rt.hover_tip.last_key) {
        g_rt.hover_tip.last_zone = zone;
        g_rt.hover_tip.last_key = key;
        /* Zero-lag sweeping across inventory/equipment slots once tooltip is already active */
        if ((zone == 2 || zone == 3) && (now_ms - g_rt.hover_tip.last_visible_ms) < 420) {
            g_rt.hover_tip.hover_since_ms = now_ms - 200;
        } else {
            g_rt.hover_tip.hover_since_ms = now_ms;
            return;
        }
    }
    if ((now_ms - g_rt.hover_tip.hover_since_ms) < 180) return;
    g_rt.hover_tip.last_visible_ms = now_ms;

    /* Measure & render floating dark-bronze tooltip card near cursor */
    int t_fpx = std::max(11, 5 * scale_factor + scale_factor / 2);
    int s_fpx = std::max(9,  4 * scale_factor + scale_factor / 2);
    auto measure_u8 = [&](int fpx, const std::string &u8) -> int {
        std::vector<uint32_t> cps;
        if (!DecodeUtf8Strict(u8, cps)) return 0;
        int w = 0;
        for (uint32_t cp : cps) w += g_rt.font.GetGlyph(fpx, cp).advance_px;
        return w;
    };
    int tw = measure_u8(t_fpx, title);
    int stw = stats_line.empty() ? 0 : measure_u8(s_fpx, stats_line);
    int sw = sub.empty() ? 0 : measure_u8(s_fpx, sub);
    int pad_x = 5 * scale_factor;
    int pad_y = 3 * scale_factor;
    int box_w = std::max(tw, std::max(stw, sw)) + pad_x * 2;
    int line1_h = t_fpx + 2 * scale_factor;
    int line_st_h = stats_line.empty() ? 0 : (s_fpx + 2 * scale_factor);
    int line2_h = sub.empty() ? 0 : (s_fpx + 2 * scale_factor);
    int box_h = pad_y * 2 + line1_h + line_st_h + line2_h;

    int mx = g_rt.mouse_surf_x;
    int my = g_rt.mouse_surf_y;
    int px0 = mx + 10 * scale_factor;
    int py0 = my - box_h - 6 * scale_factor;
    if (px0 + box_w > int(out_w) - 4) px0 = mx - box_w - 8 * scale_factor;
    if (px0 < 4) px0 = 4;
    if (py0 < 4) py0 = my + 14 * scale_factor;
    if (py0 + box_h > int(out_h) - 4) py0 = std::max(4, int(out_h) - box_h - 4);

    /* Drop shadow + dark bronze body + accent border */
    FillRectAlpha32(out_base, out_w, out_h, out_pitch,
                    px0 + 2 * scale_factor, py0 + 2 * scale_factor, box_w, box_h,
                    0, 0, 0, 128, rs, gs, bs);
    FillRectAlpha32(out_base, out_w, out_h, out_pitch,
                    px0, py0, box_w, box_h,
                    24, 19, 14, 236, rs, gs, bs);
    DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, box_w, box_h,
                     std::max(1, scale_factor / 2), accent_r, accent_g, accent_b, rs, gs, bs);
    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                          px0 + pad_x, py0 + pad_y, box_w - pad_x * 2, line1_h,
                          t_fpx, title.c_str(), 0, 255, 245, 206, rs, gs, bs);
    if (!stats_line.empty()) {
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              px0 + pad_x, py0 + pad_y + line1_h, box_w - pad_x * 2, line_st_h,
                              s_fpx, stats_line.c_str(), 0, 248, 224, 138, rs, gs, bs);
    }
    if (!sub.empty()) {
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              px0 + pad_x, py0 + pad_y + line1_h + line_st_h, box_w - pad_x * 2, line2_h,
                              s_fpx, sub.c_str(), 0, 196, 186, 162, rs, gs, bs);
    }
}

/* ============================================================================
 * 9. Integrated In-Game Esc Menu & Controls Guide (SE / MD Shared)
 * ============================================================================ */

void FillRectAlpha32(uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
                     int x0, int y0, int w, int h,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t alpha,
                     unsigned int rs, unsigned int gs, unsigned int bs) {
    int cx0 = std::max(0, x0);
    int cy0 = std::max(0, y0);
    int cx1 = std::min<int>(int(out_w), x0 + w);
    int cy1 = std::min<int>(int(out_h), y0 + h);
    if (cx0 >= cx1 || cy0 >= cy1 || alpha == 0) return;
    for (int y = cy0; y < cy1; ++y) {
        uint8_t *row = out_base + size_t(y) * out_pitch;
        for (int x = cx0; x < cx1; ++x) {
            BlendPixel32(row + size_t(x) * 4, r, g, b, alpha, rs, gs, bs);
        }
    }
}

/* align: 0 = left, 1 = center, 2 = right */
void DrawUtf8TextAligned32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    int cx0, int cy0, int cw, int ch,
    int font_px, const char *utf8, int align,
    uint8_t fg_r, uint8_t fg_g, uint8_t fg_b,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!utf8 || !utf8[0] || cw <= 0 || ch <= 0) return;
    std::vector<uint32_t> cps;
    if (!DecodeUtf8Strict(utf8, cps) || cps.empty()) return;
    int total_w = 0;
    for (uint32_t cp : cps) total_w += g_rt.font.GetGlyph(font_px, cp).advance_px;
    int pen_x = cx0;
    if (align == 1) pen_x = cx0 + std::max(0, (cw - total_w) / 2);
    else if (align == 2) pen_x = cx0 + std::max(0, cw - total_w);
    int base_y = cy0 + int(ch * 0.78);
    int cx1 = cx0 + cw;
    int cy1 = cy0 + ch;
    for (uint32_t cp : cps) {
        const CachedGlyph &g = g_rt.font.GetGlyph(font_px, cp);
        if (!g.valid) continue;
        int gx0 = pen_x + g.left;
        int gy0 = base_y - g.top;
        for (int r = 0; r < g.height; ++r) {
            int dy = gy0 + r;
            if (dy < cy0 || dy >= cy1 || dy < 0 || dy >= int(out_h)) continue;
            uint8_t *dst_row = out_base + size_t(dy) * out_pitch;
            const uint8_t *src_row = g.alpha.data() + size_t(r) * size_t(g.width);
            for (int c = 0; c < g.width; ++c) {
                int dx = gx0 + c;
                if (dx < cx0 || dx >= cx1 || dx < 0 || dx >= int(out_w)) continue;
                if (src_row[c] > 0) {
                    BlendPixel32(dst_row + size_t(dx) * 4, fg_r, fg_g, fg_b, src_row[c], rs, gs, bs);
                }
            }
        }
        pen_x += g.advance_px;
        if (pen_x >= cx1) break;
    }
}

/* ---- Floating Context Menu & 2-Pane Container Loot/Stash System ---- */

std::string FormatWeightTenthsZh(int tenths) {
    if (tenths <= 0) return "0s";
    char buf[24];
    if ((tenths % 10) == 0) {
        snprintf(buf, sizeof(buf), "%ds", tenths / 10);
    } else {
        snprintf(buf, sizeof(buf), "%d.%ds", tenths / 10, tenths % 10);
    }
    return buf;
}

void ContainerShowToast(const std::string &msg, int frames = 135) {
    g_rt.cont_modal.toast_msg = msg;
    g_rt.cont_modal.toast_frames = frames;
}

void PartyTradeShowToast(const std::string &msg, int frames = 135) {
    g_rt.trade_modal.toast_msg = msg;
    g_rt.trade_modal.toast_frames = frames;
}

void PartyStatusShowToast(const std::string &msg, int frames = 135) {
    g_rt.party_modal.toast_msg = msg;
    g_rt.party_modal.toast_frames = frames;
}

uint8_t ReadNpcComMode(uint8_t npc) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_NPCComMode == 0) return 2;
    uint16_t off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_NPCComMode));
    uint16_t seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCComMode + 2)));
    if (seg == 0) return 2;
    return mem_readb(PhysMake(seg, uint16_t(off + npc)));
}

const char *ComModeShortLabelZh(uint8_t mode, bool is_wild) {
    if (is_wild) return "狂暴";
    switch (mode) {
        case 2: return "手動指揮";
        case 4: return "遠程射擊";
        case 6: return "狂暴失控";
        case 7: return "迴避逃跑";
        case 8: return (g_rt.prof.game_id == "md") ? "積極進攻" : "近身作戰";
        default: return "手動指揮";
    }
}

const char *ComModeDescZh(uint8_t mode, bool is_wild) {
    if (is_wild) return "失去理智，戰鬥中無法控制";
    switch (mode) {
        case 2: return "戰鬥時由玩家逐回合手動下令";
        case 4: return "自動拉開距離以遠程武器射擊";
        case 6: return "不受控制地狂暴進攻周圍目標";
        case 7: return "自動遠離敵人並迴避直接交鋒";
        case 8: return "自動靠近並積極攻擊最近敵人";
        default: return "戰鬥時由玩家逐回合手動下令";
    }
}

bool CycleNpcComModeForMember(int mem_idx) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_NPCComMode == 0) return false;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1 || psz > 8 || mem_idx < 0 || mem_idx >= psz) return false;
    uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx)));
    uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
    if ((ost & 0x80u) != 0 && npc != 1) {
        PartyStatusShowToast("此隊員目前處於失控狀態，無法更改戰術");
        return false;
    }
    uint16_t off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_NPCComMode));
    uint16_t seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCComMode + 2)));
    if (seg == 0) return false;
    uint8_t cur = mem_readb(PhysMake(seg, uint16_t(off + npc)));
    /* Exact SE/MD console.c cycle: 2 (CMND) -> 4 (RANGE) -> 7 (FLEE) -> 8 (ATTK/CLOSE) -> 2 */
    uint8_t nxt = 2;
    if (cur == 2) nxt = 4;
    else if (cur == 4) nxt = 7;
    else if (cur == 7) nxt = 8;
    else nxt = 2;
    mem_writeb(PhysMake(seg, uint16_t(off + npc)), nxt);
    /* Mirror live NPCMode during combat (exact console.c behavior) */
    uint8_t in_cbt = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    if (in_cbt != 0 && active != mem_idx && (ost & 0x04u) == 0 && g_rt.prof.ds_NPCMode != 0) {
        uint16_t m_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_NPCMode));
        uint16_t m_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCMode + 2)));
        if (m_seg != 0) mem_writeb(PhysMake(m_seg, uint16_t(m_off + npc)), nxt);
    }
    g_rt.party_modal.dirty = true;
    std::string pnm = ReadPartyMemberNameZh(mem_idx);
    if (pnm.empty()) pnm = "隊員";
    PartyStatusShowToast("✓ " + pnm + " 戰鬥戰術已切換為「" + ComModeShortLabelZh(nxt, false) + "」");
    return true;
}

void ClosePartyStatusModal() {
    bool was_dirty = g_rt.party_modal.dirty;
    g_rt.party_modal.Close();
    if (was_dirty) TriggerGuestStatusRefresh();
}

bool OpenPartyStatusModal(int preferred_member = -1) {
    if (g_rt.dgroup_seg == 0) return false;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1) psz = 1;
    if (psz > 8) psz = 8;
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    if (active < 0 || active >= psz) active = 0;
    int sel = (preferred_member >= 0 && preferred_member < psz) ? preferred_member : active;

    g_rt.ctx_menu.Close();
    g_rt.cont_modal.Close();
    g_rt.trade_modal.Close();
    auto &pm = g_rt.party_modal;
    pm.Close();
    pm.open = true;
    pm.sel_member = sel;
    return true;
}

bool ExecuteQuickHeal(int preferred_member, bool from_party_modal);
bool OpenPartyTradeModal(int preferred_left, int preferred_right);

void PartyStatusActivateAction(int action_id) {
    auto &pm = g_rt.party_modal;
    if (!pm.open || g_rt.dgroup_seg == 0) return;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1) psz = 1;
    if (psz > 8) psz = 8;

    if (action_id == 20000) {
        ClosePartyStatusModal();
        return;
    }
    if (action_id >= 20010 && action_id < 20018) {
        int idx = action_id - 20010;
        if (idx < psz) pm.sel_member = idx;
        return;
    }
    if (action_id >= 20100 && action_id < 20108) {
        int idx = action_id - 20100;
        if (idx < psz) {
            pm.sel_member = idx;
            CycleNpcComModeForMember(idx);
        }
        return;
    }
    if (action_id == 20201) { /* Cycle combat mode for selected member */
        CycleNpcComModeForMember(pm.sel_member);
        return;
    }
    if (action_id == 20202) { /* Toggle Solo Mode for selected member <-> Full Party Mode */
        if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0) {
            PartyStatusShowToast("戰鬥中無法切換單人／全隊模式");
            return;
        }
        int cur_solo = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SoloMember))));
        int sel = std::max(0, std::min(psz - 1, pm.sel_member));
        ClosePartyStatusModal();
        if (cur_solo == sel) {
            BIOS_AddKeyToBuffer(0x0B30); /* '0' -> Full Party Mode */
            g_rt.hud_toast_msg = "✓ 已切換回全隊共同行動模式";
        } else {
            BIOS_AddKeyToBuffer(U7DigitBiosKey(sel + 1)); /* '1'..'8' -> Solo Member */
            std::string pnm = ReadPartyMemberNameZh(sel);
            if (pnm.empty()) pnm = "隊員" + std::to_string(sel + 1);
            g_rt.hud_toast_msg = "✓ 已切換為單人操控：" + pnm;
        }
        g_rt.hud_toast_frames = 120;
        return;
    }
    if (action_id == 20203) { /* Jump to Backpack / Equipment / Trade Modal for selected member */
        int sel = std::max(0, std::min(psz - 1, pm.sel_member));
        if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0) {
            PartyStatusShowToast("戰鬥中無法開啟背包／物品交換（請先按 B 結束戰鬥）");
            return;
        }
        ClosePartyStatusModal();
        OpenPartyTradeModal(sel, -1);
        return;
    }
    if (action_id == 20204) { /* Quick Heal selected (or most wounded) party member */
        if (!g_rt.quick_heal_enabled) {
            PartyStatusShowToast("一鍵快速治療已於啟動器設定中關閉");
            return;
        }
        int sel = std::max(0, std::min(psz - 1, pm.sel_member));
        ExecuteQuickHeal(sel, true);
        return;
    }
}

void ClosePartyTradeModal() {
    bool was_dirty = g_rt.trade_modal.dirty;
    g_rt.trade_modal.Close();
    if (was_dirty) TriggerGuestStatusRefresh();
}

void CloseContainerModal() {
    bool was_dirty = g_rt.cont_modal.dirty;
    g_rt.cont_modal.Close();
    if (was_dirty) TriggerGuestStatusRefresh();
}

std::vector<int16_t> CollectEquippedItems(int16_t npc_obj) {
    std::vector<int16_t> out;
    if (npc_obj < 0 || npc_obj >= 256 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return out;
    int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + npc_obj * 2))));
    for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        uint8_t cu = ost & 0x18u;
        if (cu == 0) break;
        if (cu == 0x18u && GuestGetAssoc(cur) == npc_obj) {
            uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cur * 2)));
            if ((shape & 0x3FFu) != 0) {
                out.push_back(cur);
            }
        }
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
        if (nxt == cur) break;
        cur = nxt;
    }
    return out;
}

/* Recursively count total quantity of items of type `target_typ` carried by `npc_obj` (including inside bags). */
int CountActorItemsByType(int16_t npc_obj, uint16_t target_typ) {
    if (npc_obj < 0 || npc_obj >= 256 || g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0) return 0;
    int total = 0;
    int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + npc_obj * 2))));
    for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
        if ((ost & 0x18u) == 0) break;
        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cur * 2)));
        uint16_t typ = shape & 0x3FFu;
        if (typ == target_typ) {
            int qty = 1;
            if (IsStackableObjType(typ) && g_rt.prof.ds_Amount != 0) {
                qty = int(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + cur * 2))) & 0xFFu);
                if (qty <= 0) qty = 1;
            }
            total += qty;
        }
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
        if (nxt == cur) break;
        cur = nxt;
    }
    return total;
}

struct ActorCombatSummary {
    int total_ac = 0;
    int total_warmth = 0;
    int best_dmg = 0;
    std::string best_weapon_name;
};

ActorCombatSummary ComputeActorCombatSummary(uint8_t npc) {
    ActorCombatSummary out;
    if (g_rt.dgroup_seg == 0) return out;
    bool is_md = (g_rt.prof.game_id == "md");
    auto eq = CollectEquippedItems(int16_t(npc));
    for (int16_t item : eq) {
        uint16_t typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item * 2))) & 0x3FFu;
        out.total_ac += GetObjArmorPoints(typ);
        if (is_md) out.total_warmth += GetObjWarmthPoints(typ);
        int dmg = GetObjDamagePoints(item);
        if (dmg > out.best_dmg) {
            out.best_dmg = dmg;
            out.best_weapon_name = LookupObjDisplayNameZh(item);
        }
    }
    if (!is_md) {
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
        if (ost & 0x40u) out.total_ac -= 3; /* Cursed */
        if (ost & 0x80u) out.total_ac += 3; /* Protected */
        if (out.total_ac < 0) out.total_ac = 0;
    }
    return out;
}

/* Build a concise, authentic 1-line stats & usage summary for an item in Trade / Equip / Container / Hover tooltip. */
std::string BuildItemStatsSummaryZh(int16_t item_obj, int16_t owner_npc, bool include_name) {
    if (item_obj < 0x100 || item_obj >= 2048 || g_rt.dgroup_seg == 0) return "";
    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2)));
    uint16_t typ = shape & 0x3FFu;
    uint16_t frm = shape >> 10;
    if (typ == 0) return "";
    uint16_t amt_raw = (g_rt.prof.ds_Amount != 0)
                           ? mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + item_obj * 2)))
                           : 0;
    uint8_t qty = uint8_t(amt_raw & 0xFFu);
    uint8_t qual = uint8_t(amt_raw >> 8);
    bool is_md = (g_rt.prof.game_id == "md");

    std::string nm = LookupObjDisplayNameZh(item_obj);
    if (nm.empty()) nm = "物品";
    std::vector<std::string> parts;

    int slot = GetObjEquipSlot(typ);
    if (slot >= 0) parts.push_back(EquipSlotLabelZh(slot));

    int dmg = GetObjDamagePoints(item_obj);
    if (dmg >= 0) {
        int rng = GetObjWeaponRange(item_obj);
        parts.push_back("傷害 " + std::to_string(dmg));
        parts.push_back((rng > 1) ? ("射程 " + std::to_string(rng)) : "近戰");
    }
    int ac = GetObjArmorPoints(typ);
    if (ac > 0) parts.push_back("防禦 +" + std::to_string(ac));
    int warm = GetObjWarmthPoints(typ);
    if (warm > 0) parts.push_back("保暖 +" + std::to_string(warm));

    auto ammo_tag = [&](const char *label, uint16_t ammo_typ) -> std::string {
        if (owner_npc >= 0 && owner_npc < 256) {
            int c = CountActorItemsByType(owner_npc, ammo_typ);
            return std::string(label) + "(" + std::to_string(c) + ")";
        }
        return std::string(label);
    };

    if (!is_md) {
        if (typ == 0x1f) parts.push_back("彈藥：" + ammo_tag("箭矢", 0x2d));
        else if (typ == 0x20) parts.push_back("彈藥：" + ammo_tag("毒鏢", 0x24));
        else if (typ == 0x25) parts.push_back("彈藥：" + ammo_tag("長矛", 0x1a));
        else if (typ == 0x28) parts.push_back("彈藥：" + ammo_tag("步槍子彈", 0x29));
        else if (typ == 0x32) {
            parts.push_back((frm > 0) ? "已裝填" : ("未裝填（按 U 裝填" + ammo_tag("火藥", 0xcc) + "）"));
        } else if (typ == 0x01 || typ == 0x1a || typ == 0x1b || typ == 0x2c) {
            parts.push_back("可投擲");
        } else if (typ == 0x89 || typ == 0x8a || typ == 0xf0 || typ == 0xf1) {
            parts.push_back("投擲爆炸物");
        } else if (typ == 0x86) {
            parts.push_back("醫療：按 U 或 H 鍵包紮回復 1~5 HP");
        } else if (typ == 0xd0) {
            parts.push_back("照明：按 U 點燃並裝備");
        } else if (typ == 0xcc) {
            parts.push_back("供竹製燧發槍裝填火藥");
        } else if (IsContainerObjType(typ)) {
            parts.push_back("容器：按 E 展開檢視內部");
        }
    } else {
        if (typ == 0x29 || typ == 0x2a) parts.push_back("彈藥：" + ammo_tag("手槍子彈", 0x39));
        else if (typ == 0x2b) parts.push_back("彈藥：" + ammo_tag("霰彈", 0x3a) + " · 扇形散射");
        else if (typ == 0x2c) parts.push_back("彈藥：" + ammo_tag("步槍子彈", 0x3b));
        else if (typ == 0x2d) {
            const char *m = (qual == 0) ? "複合" : ((qual == 1) ? "步槍" : "霰彈");
            parts.push_back("模式：" + std::string(m) + "（按 U 切換）");
            parts.push_back(ammo_tag("步槍", 0x3b) + "/" + ammo_tag("霰彈", 0x3a));
        } else if (typ == 0x2e) parts.push_back("彈藥：" + ammo_tag("獵象槍子彈", 0x3c));
        else if (typ == 0x2f) parts.push_back("彈藥：" + ammo_tag("投石彈丸", 0x3f));
        else if (typ == 0x30) parts.push_back("彈藥：" + ammo_tag("箭矢", 0x40));
        else if (typ == 0xf0 || typ == 0xf1) {
            parts.push_back("能量剩 " + std::to_string(int(qty)) + "（鐳碎片補充）");
        } else if (typ == 0x139) parts.push_back("無限彈藥 · 超高火力");
        else if (typ == 0x144) parts.push_back("醫療：按 U 或 H 鍵回滿體力／復活隊員");
        else if (typ == 0x49) parts.push_back("火星漿果：提升感知距離潛能");
        else if (typ == 0x4a) parts.push_back("火星漿果：開啟精神感應潛能");
        else if (typ == 0x4b) parts.push_back("火星漿果：開啟空間定位潛能");
        else if (typ == 0x4c) parts.push_back("火星漿果：解除中毒（但會扣血暈眩）");
        else if (typ == 0x6d || typ == 0x6f || typ == 0x71 || typ == 0x73 || typ == 0x75) {
            parts.push_back("照明：按 U 點燃裝備");
        } else if (IsContainerObjType(typ)) {
            parts.push_back("容器：按 E 展開檢視內部");
        }
    }

    if (parts.empty()) {
        parts.push_back("重量 " + FormatWeightTenthsZh(GetSubtreeWeightTenths(item_obj)));
        if (IsUsableObjType(typ)) parts.push_back("按 U 可使用");
        else parts.push_back("按 L 可察看詳情");
    } else if (dmg < 0 && ac <= 0 && warm <= 0) {
        parts.push_back("重 " + FormatWeightTenthsZh(GetSubtreeWeightTenths(item_obj)));
    }

    std::string res = include_name ? (nm + "  ｜  ") : "";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) res += include_name ? "  ·  " : " · ";
        res += parts[i];
    }
    return res;
}

/* Exact DOS DeleteObj() for a non-container inventory item (obj >= 0x101) returning it to FreeObjHead. */
bool DeleteGuestInventoryObj(int16_t item_obj, int16_t owner_npc) {
    if (item_obj < 0x101 || item_obj >= 2048 || owner_npc < 0 || owner_npc >= 256 ||
        g_rt.dgroup_seg == 0 || g_rt.prof.ds_Link == 0 ||
        g_rt.prof.ds_FreeObjHead == 0 || g_rt.prof.ds_FreeObjCount == 0) {
        return false;
    }
    /* Find previous node in owner_npc's inventory Link chain */
    int16_t prev = owner_npc;
    bool found = false;
    for (int guard = 0; guard < 1024; ++guard) {
        int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + prev * 2))));
        if (nxt == item_obj) { found = true; break; }
        if (nxt < 0 || nxt >= 2048 || nxt == prev) break;
        uint8_t nost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + nxt)));
        if ((nost & 0x18u) == 0) break;
        prev = nxt;
    }
    if (!found) return false;

    int16_t after = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + item_obj * 2))));
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2)), 0);
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + prev * 2)), uint16_t(after));
    int16_t free_head = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_FreeObjHead)));
    int16_t free_cnt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_FreeObjCount)));
    mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + item_obj * 2)), uint16_t(free_head));
    mem_writew(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_FreeObjHead), uint16_t(item_obj));
    mem_writew(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_FreeObjCount), uint16_t(free_cnt + 1));
    return true;
}

int CountPartyHealingSupplies() {
    if (g_rt.dgroup_seg == 0) return 0;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1) return 0;
    if (psz > 8) psz = 8;
    uint16_t heal_typ = (g_rt.prof.game_id == "md") ? 0x144u : 0x86u;
    int total = 0;
    for (int i = 0; i < psz; ++i) {
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        if (nst & 0x10u) continue;
        total += CountActorItemsByType(int16_t(npc), heal_typ);
    }
    return total;
}

/* Authentic 1-key Quick Heal: consumes 1 real bandage (SE 0x86, +1..5 HP) or 1 real oxygenated air bottle
 * (MD 0x144, full HP) from party inventories to heal `preferred_member` (if wounded) or the most wounded member. */
bool ExecuteQuickHeal(int preferred_member, bool from_party_modal) {
    auto show_msg = [&](const std::string &msg) {
        if (from_party_modal && g_rt.party_modal.open) {
            PartyStatusShowToast(msg);
        } else {
            g_rt.hud_toast_msg = msg;
            g_rt.hud_toast_frames = 120;
        }
    };
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_HitPoints == 0) return false;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1) return false;
    if (psz > 8) psz = 8;

    bool is_md = (g_rt.prof.game_id == "md");
    uint16_t heal_typ = is_md ? 0x144u : 0x86u;

    int target_idx = -1;
    if (preferred_member >= 0 && preferred_member < psz) {
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + preferred_member)));
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
        uint8_t mhp = ComputeNpcMaxHp(npc);
        if ((nst & 0x10u) == 0 && hp < mhp) target_idx = preferred_member;
    }
    if (target_idx < 0) {
        int worst_pct = 101;
        for (int i = 0; i < psz; ++i) {
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
            if (nst & 0x10u) continue;
            uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
            uint8_t mhp = ComputeNpcMaxHp(npc);
            if (hp < mhp && mhp > 0) {
                int pct = (int(hp) * 100) / int(mhp);
                if (pct < worst_pct) {
                    worst_pct = pct;
                    target_idx = i;
                }
            }
        }
    }
    if (target_idx < 0) {
        show_msg("全隊體力皆已全滿，無需治療");
        return false;
    }

    /* Search living party members' inventories (and bags) for a real healing item */
    int16_t found_obj = -1;
    int16_t found_owner = -1;
    for (int i = 0; i < psz && found_obj < 0; ++i) {
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        if (nst & 0x10u) continue;
        int16_t cur = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + npc * 2))));
        for (int guard = 0; cur >= 0 && cur < 2048 && guard < 1024; ++guard) {
            uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cur)));
            if ((ost & 0x18u) == 0) break;
            uint16_t typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cur * 2))) & 0x3FFu;
            if (typ == heal_typ && cur >= 0x101) {
                found_obj = cur;
                found_owner = int16_t(npc);
                break;
            }
            int16_t nxt = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Link + cur * 2))));
            if (nxt == cur) break;
            cur = nxt;
        }
    }
    if (found_obj < 0) {
        show_msg(is_md ? "隊伍中沒有含氧氣瓶，可按 R（手把 LT）休息回血"
                       : "隊伍中沒有布條（繃帶），可按 R（手把 LT）紮營回血");
        return false;
    }

    /* Consume 1 unit cleanly (exact SetQuan / DeleteObj) */
    uint16_t amt_raw = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + found_obj * 2)));
    uint8_t qty = uint8_t(amt_raw & 0xFFu);
    if (qty > 1) {
        uint16_t new_amt = uint16_t((amt_raw & 0xFF00u) | uint16_t(qty - 1));
        mem_writew(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + found_obj * 2)), new_amt);
    } else {
        if (!DeleteGuestInventoryObj(found_obj, found_owner)) {
            show_msg("無法消耗治療道具");
            return false;
        }
    }

    /* Apply exact authentic DOS heal formula */
    uint8_t t_npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + target_idx)));
    uint8_t old_hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + t_npc)));
    uint8_t mhp = ComputeNpcMaxHp(t_npc);
    int heal_amt = is_md ? int(mhp - old_hp) : (1 + int((U7NowMs() ^ uint64_t(t_npc * 17)) % 5));
    uint8_t new_hp = uint8_t(std::min<int>(mhp, int(old_hp) + heal_amt));
    int gained = int(new_hp) - int(old_hp);
    mem_writeb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + t_npc)), new_hp);

    if (g_rt.prof.ds_StatusDirty != 0) {
        mem_writeb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDirty), 1);
    }
    if (from_party_modal && g_rt.party_modal.open) {
        g_rt.party_modal.dirty = true;
    } else {
        TriggerGuestStatusRefresh();
    }

    std::string pnm = ReadPartyMemberNameZh(target_idx);
    if (pnm.empty()) pnm = "隊員" + std::to_string(target_idx + 1);
    int rem = CountPartyHealingSupplies();
    char msg[160];
    if (is_md) {
        snprintf(msg, sizeof(msg), "✓ 已用含氧氣瓶為 %s 回滿體力（+%d，%d/%d，剩 %d 瓶）",
                 pnm.c_str(), gained, int(new_hp), int(mhp), rem);
    } else {
        snprintf(msg, sizeof(msg), "✓ 已用布條為 %s 包紮（+%d HP，%d/%d，剩 %d 條）",
                 pnm.c_str(), gained, int(new_hp), int(mhp), rem);
    }
    show_msg(msg);
    return true;
}

void U7StartInventoryItemAction(int mem_idx, int16_t item_obj, bool is_equip, int cmd_id) {
    if (g_rt.dgroup_seg == 0 || item_obj < 0x100) return;
    if (g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle) return;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1 || psz > 8) psz = 1;
    if (mem_idx < 0 || mem_idx >= psz) mem_idx = 0;
    int16_t target_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));
    /* Keep Party Trade / Equipment modal open during Equip/Unequip (cmd 8) so player can swap multiple pieces seamlessly! */
    bool keep_trade_open = (cmd_id == 8 && g_rt.trade_modal.open);
    bool was_dirty = g_rt.trade_modal.dirty;
    if (!keep_trade_open) {
        g_rt.trade_modal.Close();
    }
    g_rt.cont_modal.Close();
    g_rt.ctx_menu.Close();
    auto &a = g_rt.u7.act;
    if (a.walk_holding) Mouse_ButtonReleased(0);
    a = RuntimeState::U7Action{};
    a.stage = RuntimeState::U7ActStage::WaitInvenSlot;
    a.inven_action_member = mem_idx;
    a.inven_action_obj = item_obj;
    a.inven_action_is_equip = is_equip;
    a.inven_action_cmd = cmd_id;
    a.timeout_frames = 24;
    uint8_t sd = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
    int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
    int16_t inv_owner = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InvenOwner)));
    if (was_dirty || sd != 0x92 || st_mem != mem_idx || inv_owner != target_npc) {
        if (sd == 0x90) BIOS_AddKeyToBuffer(0x372A /* '*' */);
        BIOS_AddKeyToBuffer(uint16_t(0x3B00 + mem_idx * 0x100)); /* F1..F8 */
        if (keep_trade_open) g_rt.trade_modal.dirty = false;
        a.wait_frames = 2;
    } else {
        a.wait_frames = 1;
    }
}

bool OpenPartyTradeModal(int preferred_left = -1, int preferred_right = -1) {
    if (g_rt.dgroup_seg == 0) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0) {
        g_rt.hud_toast_msg = "戰鬥中無法開啟背包／物品交換（請先按 B 結束戰鬥）";
        g_rt.hud_toast_frames = 150;
        return false;
    }
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1) psz = 1;
    if (psz > 8) psz = 8;
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    if (active < 0 || active >= psz) active = 0;

    int lm = (preferred_left >= 0 && preferred_left < psz) ? preferred_left : active;
    int rm = (psz >= 2)
                 ? ((preferred_right >= 0 && preferred_right < psz && preferred_right != lm)
                        ? preferred_right
                        : ((lm == 0) ? 1 : 0))
                 : lm;

    g_rt.ctx_menu.Close();
    g_rt.cont_modal.Close();
    g_rt.party_modal.Close();
    auto &tm = g_rt.trade_modal;
    tm.Close();
    tm.open = true;
    tm.left_member = lm;
    tm.right_member = rm;
    tm.equip_view = (psz < 2);
    return true;
}

/* Validate a Party Trade pane's nested container stack against its root party member NPC. */
void PartyTradeValidateStack(std::vector<int16_t> &stack, int16_t root_npc) {
    if (stack.empty() || g_rt.dgroup_seg == 0) return;
    int16_t expected_parent = root_npc;
    for (size_t i = 0; i < stack.size(); ++i) {
        int16_t cobj = stack[i];
        bool ok = false;
        if (cobj >= 0x100 && cobj < 2048) {
            uint16_t sh = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cobj * 2)));
            uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + cobj)));
            if ((sh & 0x3FFu) != 0 && (ost & 0x18u) != 0 && GuestGetAssoc(cobj) == expected_parent) {
                ok = true;
            }
        }
        if (!ok) {
            stack.resize(i);
            return;
        }
        expected_parent = cobj;
    }
}

bool PartyTradeOpenContainer(int16_t cont_obj, bool is_left) {
    auto &tm = g_rt.trade_modal;
    if (!tm.open || cont_obj < 0x100 || cont_obj >= 2048 || g_rt.dgroup_seg == 0) return false;
    uint16_t sh = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cont_obj * 2)));
    uint16_t typ = sh & 0x3FFu;
    if (!IsContainerObjType(typ)) return false;
    if (IsContainerStrictlyLocked(cont_obj)) {
        PartyTradeShowToast("此容器已上鎖，無法檢視內容");
        return false;
    }
    int mem_idx = is_left ? tm.left_member : tm.right_member;
    int16_t root_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));
    auto &stack = is_left ? tm.left_stack : tm.right_stack;
    PartyTradeValidateStack(stack, root_npc);
    int16_t cur_owner = stack.empty() ? root_npc : stack.back();
    if (GuestGetAssoc(cont_obj) != cur_owner) return false;

    /* Flip closed-but-unlocked lid open cleanly (frame 1 -> 0) */
    if (IsContainerClosedUnlocked(cont_obj)) {
        PhysPt sh_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cont_obj * 2));
        mem_writew(sh_pt, typ);
        tm.dirty = true;
    }
    stack.push_back(cont_obj);
    if (is_left) tm.left_scroll = 0; else tm.right_scroll = 0;
    tm.last_row_action = 0;
    tm.last_row_click_ms = 0;
    std::string cnm = LookupObjDisplayNameZh(cont_obj);
    if (cnm.empty()) cnm = "容器";
    PartyTradeShowToast("✓ 已開啟「" + cnm + "」（點「回上一層」或 Backspace 返回）");
    return true;
}

bool PartyTradeTransferItem(int16_t item_obj, bool left_to_right) {
    auto &tm = g_rt.trade_modal;
    if (!tm.open || item_obj < 0x100 || g_rt.dgroup_seg == 0) return false;
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 2) { ClosePartyTradeModal(); return false; }
    if (psz > 8) psz = 8;
    int src_idx = left_to_right ? tm.left_member : tm.right_member;
    int dst_idx = left_to_right ? tm.right_member : tm.left_member;
    if (src_idx < 0 || src_idx >= psz || dst_idx < 0 || dst_idx >= psz || src_idx == dst_idx) return false;

    int16_t src_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + src_idx))));
    int16_t dst_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + dst_idx))));
    uint8_t src_nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + src_npc)));
    uint8_t dst_nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + dst_npc)));
    if ((src_nst & 0x10u) != 0 || (dst_nst & 0x10u) != 0) {
        PartyTradeShowToast("陣亡隊員無法進行物品交換");
        return false;
    }

    auto &src_stack = left_to_right ? tm.left_stack : tm.right_stack;
    auto &dst_stack = left_to_right ? tm.right_stack : tm.left_stack;
    PartyTradeValidateStack(src_stack, src_npc);
    PartyTradeValidateStack(dst_stack, dst_npc);
    int16_t src_owner = src_stack.empty() ? src_npc : src_stack.back();
    int16_t dst_owner = dst_stack.empty() ? dst_npc : dst_stack.back();
    bool dst_is_container = (dst_owner >= 0x100);

    int str_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + dst_npc))));
    int dst_w = ComputeActorWeightTenths(dst_npc);
    int item_w = GetSubtreeWeightTenths(item_obj);
    if (dst_w + item_w > str_v * 20) {
        std::string dnm = ReadPartyMemberNameZh(dst_idx);
        if (dnm.empty()) dnm = "對方";
        PartyTradeShowToast(dnm + " 負重不足，無法接收此物品");
        return false;
    }
    if (dst_is_container) {
        if (!CanPutItemInContainer(dst_owner, item_obj)) {
            auto existing = CollectDirectChildren(dst_owner, false);
            if (existing.size() >= 16) {
                PartyTradeShowToast("對方開啟的容器已滿（最多 16 件）");
            } else {
                uint16_t ityp = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2))) & 0x3FFu;
                if (IsContainerObjType(ityp)) {
                    PartyTradeShowToast("容器無法放入另一個容器內（請先將接收側返回上一層）");
                } else {
                    PartyTradeShowToast("此物品無法放入該容器內");
                }
            }
            return false;
        }
    } else {
        auto dst_inv = CollectDirectChildren(dst_npc, true);
        if (dst_inv.size() >= 16) {
            std::string dnm = ReadPartyMemberNameZh(dst_idx);
            if (dnm.empty()) dnm = "對方";
            PartyTradeShowToast(dnm + " 背包已滿（最多 16 格）");
            return false;
        }
    }

    std::string inm = LookupObjDisplayNameZh(item_obj);
    if (inm.empty()) inm = "物品";
    std::string dnm = ReadPartyMemberNameZh(dst_idx);
    if (dnm.empty()) dnm = "夥伴";
    std::string dst_desc = dnm;
    if (dst_is_container) {
        std::string cnm = LookupObjDisplayNameZh(dst_owner);
        if (!cnm.empty()) dst_desc += "的「" + cnm + "」";
    }

    uint8_t coord_use = dst_is_container ? uint8_t(0x08 /* CONTAINED */) : uint8_t(0x10 /* INVEN */);
    if (RelinkItemIntoOwner(item_obj, src_owner, dst_owner, coord_use)) {
        tm.dirty = true;
        PartyTradeShowToast("✓ 已將「" + inm + "」移交至 " + dst_desc);
        return true;
    }
    PartyTradeShowToast("移交失敗");
    return false;
}

void PartyTradeActivateAction(int action_id) {
    auto &tm = g_rt.trade_modal;
    if (!tm.open) return;
    if (action_id == 5000) {
        ClosePartyTradeModal();
        return;
    }
    if (action_id == 5001) { /* Swap Left <-> Right (preserves each pane's opened container stack!) */
        if (!tm.equip_view) {
            std::swap(tm.left_member, tm.right_member);
            std::swap(tm.left_scroll, tm.right_scroll);
            std::swap(tm.left_sel, tm.right_sel);
            std::swap(tm.left_stack, tm.right_stack);
        }
        tm.last_row_action = 0;
        return;
    }
    if (action_id == 5002) { /* Toggle Equipment View on Right Pane */
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz >= 2) {
            tm.equip_view = !tm.equip_view;
            tm.right_scroll = 0;
            tm.right_sel = 0;
            tm.last_row_action = 0;
        }
        return;
    }
    if (action_id == 5003) { /* Jump to Party Status & Attributes Modal (P) */
        int sel_m = tm.left_member;
        ClosePartyTradeModal();
        g_rt.party_modal.Close();
        g_rt.party_modal.open = true;
        g_rt.party_modal.sel_member = sel_m;
        return;
    }
    if (action_id >= 5100 && action_id < 5108) { /* Select Left member (clicking active tab returns to root) */
        int idx = action_id - 5100;
        if (!tm.equip_view && idx == tm.right_member) {
            std::swap(tm.left_member, tm.right_member);
            std::swap(tm.left_scroll, tm.right_scroll);
            std::swap(tm.left_sel, tm.right_sel);
            std::swap(tm.left_stack, tm.right_stack);
        } else {
            tm.left_member = idx;
            tm.left_scroll = 0;
            tm.left_sel = 0;
            tm.left_stack.clear();
            if (tm.equip_view) {
                tm.right_scroll = 0;
                tm.right_sel = 0;
            }
        }
        tm.last_row_action = 0;
        return;
    }
    if (action_id >= 5200 && action_id < 5208) { /* Select Right member (clicking active tab returns to root) */
        int idx = action_id - 5200;
        if (idx == tm.left_member) {
            std::swap(tm.left_member, tm.right_member);
            std::swap(tm.left_scroll, tm.right_scroll);
            std::swap(tm.left_sel, tm.right_sel);
            std::swap(tm.left_stack, tm.right_stack);
        } else {
            tm.right_member = idx;
            tm.right_scroll = 0;
            tm.right_sel = 0;
            tm.right_stack.clear();
        }
        tm.last_row_action = 0;
        return;
    }
    if (action_id == 5300) { if (tm.left_scroll > 0) tm.left_scroll--; return; }
    if (action_id == 5301) { tm.left_scroll++; return; }
    if (action_id == 5310) { if (tm.right_scroll > 0) tm.right_scroll--; return; }
    if (action_id == 5311) { tm.right_scroll++; return; }
    if (action_id == 5400) { /* Left Go Up One Level */
        if (!tm.left_stack.empty()) {
            tm.left_stack.pop_back();
            tm.left_scroll = 0;
            tm.left_sel = 0;
            tm.last_row_action = 0;
        }
        return;
    }
    if (action_id == 5401) { /* Right Go Up One Level */
        if (!tm.right_stack.empty()) {
            tm.right_stack.pop_back();
            tm.right_scroll = 0;
            tm.right_sel = 0;
            tm.last_row_action = 0;
        }
        return;
    }
    if (action_id >= 6000 && action_id < 8000) {
        tm.last_row_action = 0;
        PartyTradeTransferItem(int16_t(action_id - 6000), true);
        return;
    }
    if (action_id >= 8000 && action_id < 10000) {
        tm.last_row_action = 0;
        PartyTradeTransferItem(int16_t(action_id - 8000), false);
        return;
    }
    if (action_id >= 14000 && action_id < 16000) { /* Unequip equipped item on Right equip pane */
        int16_t eq_obj = int16_t(action_id - 14000);
        U7StartInventoryItemAction(tm.left_member, eq_obj, true, 8);
        return;
    }
    if (action_id >= 16000 && action_id < 18000) { /* Smart Equip/Use/Look from Left pane in equip_view */
        int16_t it_obj = int16_t(action_id - 16000);
        if (!tm.left_stack.empty()) {
            PartyTradeShowToast("請先將此物品移至背包頂層再裝備或使用");
            return;
        }
        uint16_t sh = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + it_obj * 2)));
        uint16_t typ = sh & 0x3FFu;
        if (IsContainerObjType(typ)) {
            PartyTradeOpenContainer(it_obj, true);
        } else if (IsEquipableObjType(typ)) {
            U7StartInventoryItemAction(tm.left_member, it_obj, false, 8);
        } else if (IsUsableObjType(typ)) {
            U7StartInventoryItemAction(tm.left_member, it_obj, false, 3);
        } else {
            U7StartInventoryItemAction(tm.left_member, it_obj, false, 6);
        }
        return;
    }
    if (action_id >= 10000 && action_id < 14000) {
        bool is_left = (action_id < 12000);
        int16_t cont_obj = int16_t(action_id - (is_left ? 10000 : 12000));
        int64_t now_ms = U7NowMs();
        if (tm.last_row_action == action_id && (now_ms - tm.last_row_click_ms) <= 480) {
            PartyTradeOpenContainer(cont_obj, is_left);
        } else {
            tm.last_row_action = action_id;
            tm.last_row_click_ms = now_ms;
            std::string cnm = LookupObjDisplayNameZh(cont_obj);
            if (cnm.empty()) cnm = "容器";
            PartyTradeShowToast("再點一下（雙擊）「" + cnm + "」即可開啟內容清單", 90);
        }
        return;
    }
}

void OpenContainerModal(int16_t container_obj, bool is_map_container) {
    if (container_obj < 0 || container_obj >= 2048 || g_rt.dgroup_seg == 0) return;
    if (IsContainerStrictlyLocked(container_obj)) return;
    /* If the lid is closed but unlocked (frame == 1), flip lid open (frame -> 0) cleanly
     * WITHOUT calling SearchObj() so contents stay neatly inside the container! */
    bool lid_flipped = false;
    if (IsContainerClosedUnlocked(container_obj)) {
        PhysPt sh_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + container_obj * 2));
        uint16_t typ = mem_readw(sh_pt) & 0x3FFu;
        mem_writew(sh_pt, typ); /* frame = 0 (open lid) */
        lid_flipped = true;
        if (!is_map_container && g_rt.prof.ds_StatusDirty != 0) {
            mem_writeb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDirty), 1);
        }
    }
    g_rt.ctx_menu.Close();
    auto &cm = g_rt.cont_modal;
    cm.Close();
    cm.open = true;
    cm.dirty = (lid_flipped && !is_map_container);
    cm.container_obj = container_obj;
    cm.is_map_container = is_map_container;
    if (is_map_container) {
        PhysPt cpt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + container_obj * 3));
        uint8_t b0 = mem_readb(cpt + 0), b1 = mem_readb(cpt + 1), b2 = mem_readb(cpt + 2);
        cm.cont_wx = (int(b0) | (int(b1) << 8)) & 0x3FF;
        cm.cont_wy = ((int(b1) | (int(b2) << 8)) >> 2) & 0x3FF;
        cm.cont_wz = (b2 >> 4) & 0x0F;
    }
    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1 || psz > 8) psz = 1;
    cm.recipient_member = (active >= 0 && active < psz) ? active : 0;
    if (!is_map_container) {
        int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
        if (st_mem >= 0 && st_mem < psz) cm.recipient_member = st_mem;
    }
}

bool ContainerTakeItem(int16_t item_obj) {
    auto &cm = g_rt.cont_modal;
    if (!cm.open || cm.container_obj < 0 || item_obj < 0x100 || g_rt.dgroup_seg == 0) return false;
    if (g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle) return false;

    /* Verify item is still a direct child of container_obj */
    uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + item_obj)));
    if ((ost & 0x18u) == 0 || GuestGetAssoc(item_obj) != cm.container_obj) return false;

    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1 || psz > 8) psz = 1;
    int mem_idx = std::max(0, std::min(psz - 1, cm.recipient_member));
    int16_t rec_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));

    /* Check recipient alive, weight & inventory slot capacity before touching guest state */
    uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + rec_npc)));
    if ((nst & 0x10u) != 0) {
        ContainerShowToast("該隊員已陣亡，請改選其他隊員");
        cm.take_all_active = false;
        return false;
    }
    uint16_t item_shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item_obj * 2)));
    uint16_t item_typ = item_shape & 0x3FFu;
    if (cm.is_map_container && !IsTakeableMapObj(item_obj)) {
        ContainerShowToast("此物品無法拾取");
        return false;
    }
    int str_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + rec_npc))));
    int cur_w = ComputeActorWeightTenths(rec_npc);
    int item_w = GetSubtreeWeightTenths(item_obj);
    if (cm.is_map_container && cur_w + item_w > str_v * 20) {
        ContainerShowToast("負重不足，無法拿取（可切換其他隊員）");
        cm.take_all_active = false;
        return false;
    }
    auto rec_inv = CollectDirectChildren(rec_npc, true);
    if (rec_inv.size() >= 16) {
        ContainerShowToast("該隊員背包已滿（最多 16 格）");
        cm.take_all_active = false;
        return false;
    }

    if (cm.is_map_container) {
        int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
        int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
        int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
        if (int(map_z) != cm.cont_wz) {
            CloseContainerModal();
            return false;
        }
        int dx = U7WrappedDelta(cm.cont_wx, int(map_x));
        int dy = U7WrappedDelta(cm.cont_wy, int(map_y));
        if (std::max(std::abs(dx), std::abs(dy)) > 1) {
            ContainerShowToast("距離容器過遠，請先靠近");
            cm.take_all_active = false;
            return false;
        }
    }

    std::string nm = LookupObjDisplayNameZh(item_obj);
    if (nm.empty()) nm = "物品";

    /* Direct atomic relink into recipient's backpack (no floor pop, no Solo-Mode camera jump,
     * no orphaned items on map, instant Take-All, 100% Link[] / save-format fidelity!) */
    if (RelinkItemIntoOwner(item_obj, cm.container_obj, rec_npc, 0x10 /* INVEN */)) {
        cm.dirty = true;
        ContainerShowToast(cm.is_map_container ? ("✓ 已拿取：" + nm) : ("✓ 已取出：" + nm));
        return true;
    }
    ContainerShowToast("無法取出此物品");
    cm.take_all_active = false;
    return false;
}

bool ContainerDepositItem(int16_t item_obj) {
    auto &cm = g_rt.cont_modal;
    if (!cm.open || cm.container_obj < 0 || item_obj < 0x100 || g_rt.dgroup_seg == 0) return false;
    if (g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle) return false;

    int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
    if (psz < 1 || psz > 8) psz = 1;
    int mem_idx = std::max(0, std::min(psz - 1, cm.recipient_member));
    int16_t src_npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));

    if (cm.is_map_container) {
        int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
        int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
        int dx = U7WrappedDelta(cm.cont_wx, int(map_x));
        int dy = U7WrappedDelta(cm.cont_wy, int(map_y));
        if (std::max(std::abs(dx), std::abs(dy)) > 1) {
            ContainerShowToast("距離容器過遠，請先靠近");
            return false;
        }
    }
    if (!CanPutItemInContainer(cm.container_obj, item_obj)) {
        auto existing = CollectDirectChildren(cm.container_obj, false);
        if (existing.size() >= 16) {
            ContainerShowToast("容器已滿（最多 16 件）");
        } else {
            ContainerShowToast("此物品無法放入該容器");
        }
        return false;
    }
    std::string nm = LookupObjDisplayNameZh(item_obj);
    if (nm.empty()) nm = "物品";
    if (RelinkItemIntoOwner(item_obj, src_npc, cm.container_obj, 0x08 /* CONTAINED */)) {
        cm.dirty = true;
        ContainerShowToast("✓ 已存入：" + nm);
        return true;
    }
    ContainerShowToast("存入失敗");
    return false;
}

void ContainerModalActivateAction(int action_id) {
    auto &cm = g_rt.cont_modal;
    if (!cm.open) return;
    if (action_id == 900) {
        CloseContainerModal();
        return;
    }
    if (action_id >= 910 && action_id < 918) {
        cm.recipient_member = action_id - 910;
        cm.right_scroll = 0;
        return;
    }
    if (action_id == 950) { /* Take All */
        cm.take_all_active = true;
        cm.take_all_cooldown = 0;
        return;
    }
    if (action_id == 960) {
        if (cm.left_scroll > 0) cm.left_scroll--;
        return;
    }
    if (action_id == 961) {
        cm.left_scroll++;
        return;
    }
    if (action_id == 970) {
        if (cm.right_scroll > 0) cm.right_scroll--;
        return;
    }
    if (action_id == 971) {
        cm.right_scroll++;
        return;
    }
    if (action_id >= 1000 && action_id < 3000) {
        cm.take_all_active = false;
        ContainerTakeItem(int16_t(action_id - 1000));
        return;
    }
    if (action_id >= 3000 && action_id < 5000) {
        cm.take_all_active = false;
        ContainerDepositItem(int16_t(action_id - 3000));
        return;
    }
}

bool OpenContextMenuAt(int vx, int vy, int sx, int sy, RuntimeState::U7Zone zone) {
    if (g_rt.dgroup_seg == 0) return false;
    g_rt.ctx_menu.Close();
    auto &cm = g_rt.ctx_menu;

    if (zone == RuntimeState::U7Zone::Map) {
        int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
        int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
        int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
        int wx = ((vx >> 4) + int(map_x) - 5) & 0x3FF;
        int wy = ((vy >> 4) + int(map_y) - 5) & 0x3FF;
        int16_t obj = FindTopHoverObjAtWorldTile(wx, wy, int(map_z));
        if (obj < 0) return false; /* Bare terrain tile: let normal Look handle it */

        bool is_party = false;
        std::string title = LookupObjDisplayNameZh(obj, &is_party);
        if (title.empty()) title = (obj < 256) ? "人物" : "物件";

        cm.open = true;
        cm.anchor_sx = sx;
        cm.anchor_sy = sy;
        cm.target_vx = ((vx >> 4) << 4) + 8;
        cm.target_vy = ((vy >> 4) << 4) + 8;
        cm.target_obj = obj;
        cm.target_wx = wx;
        cm.target_wy = wy;
        cm.target_wz = int(map_z);
        cm.is_map_target = true;
        cm.is_equip_slot = false;
        cm.title = title;
        cm.sel_idx = 0;

        if (obj < 256) {
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + obj)));
            bool dead = (nst & 0x10u) != 0;
            bool hostile = ((nst & 0x20u) != 0) && !is_party;
            uint8_t leader = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Party));
            if (dead) {
                cm.items.push_back({"察看", "L", 6, true, false});
            } else if (hostile) {
                cm.items.push_back({"攻擊目標", "A", 7, true, true});
                cm.items.push_back({"察看", "L", 6, false, false});
            } else if (is_party) {
                int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
                if (obj != leader) {
                    cm.items.push_back({"交談", "T", 1, true, false});
                }
                if (psz >= 2) {
                    cm.items.push_back({"交換物品", "I", 11, obj == leader, false});
                }
                cm.items.push_back({"察看", "L", 6, false, false});
            } else {
                cm.items.push_back({"交談", "T", 1, true, false});
                cm.items.push_back({"察看", "L", 6, false, false});
                cm.items.push_back({"攻擊", "A", 7, false, true});
            }
        } else {
            uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2)));
            uint16_t typ = shape & 0x3FFu;
            bool is_cont = IsContainerObjType(typ);
            bool locked = is_cont && IsContainerStrictlyLocked(obj);
            bool closed_unlocked = is_cont && IsContainerClosedUnlocked(obj);
            bool usable = IsUsableObjType(typ);
            bool takeable = IsTakeableMapObj(obj);
            bool movable = takeable || IsPushableObjType(typ);

            if (is_cont && !locked) {
                std::string lbl;
                if (closed_unlocked) {
                    lbl = "掀開並檢視清單";
                } else {
                    auto kids = CollectDirectChildren(obj, false);
                    lbl = kids.empty() ? "開啟內容清單（空）"
                                       : ("開啟內容清單 (" + std::to_string(kids.size()) + ")");
                }
                cm.items.push_back({lbl, "清單", 2, true, false});
                if (usable) {
                    cm.items.push_back({closed_unlocked ? "原版掀蓋攤開" : "關上蓋子 / 使用", "U", 3, false, false});
                }
                if (takeable) cm.items.push_back({"拾取整件", "G", 4, false, false});
                if (movable) cm.items.push_back({"搬移", "M", 5, false, false});
                if (!closed_unlocked) {
                    cm.items.push_back({"原版攤開察看", "L", 6, false, false});
                } else {
                    cm.items.push_back({"察看", "L", 6, false, false});
                }
            } else if (is_cont && locked) {
                cm.items.push_back({"已上鎖／釘死（試開）", "U", 3, true, false});
                cm.items.push_back({"察看", "L", 6, false, false});
                if (takeable) cm.items.push_back({"拾取", "G", 4, false, false});
                if (movable) cm.items.push_back({"搬移", "M", 5, false, false});
            } else {
                bool has_prim = false;
                if (usable) {
                    cm.items.push_back({"使用", "U", 3, true, false});
                    has_prim = true;
                }
                if (takeable) {
                    cm.items.push_back({"拿取", "G", 4, !has_prim, false});
                    has_prim = true;
                }
                if (movable) {
                    cm.items.push_back({"搬移", "M", 5, false, false});
                }
                cm.items.push_back({"察看", "L", 6, !has_prim, false});
            }
        }
        return !cm.items.empty();
    }

    if (zone == RuntimeState::U7Zone::EquipInvenSlot) {
        int16_t obj = -1;
        bool is_eq = false;
        if (vx >= 248 && vx < 312 && vy >= 32 && vy < 96) {
            int col = (vx - 248) >> 4;
            int row = (vy - 32) >> 4;
            int slot = row * 4 + col;
            if (slot >= 0 && slot < 16) {
                obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_InvenSlotObj + slot * 2))));
            }
        } else {
            int eq = PickEquipSlotAtVirtual(vx, vy);
            if (eq >= 0 && g_rt.prof.ds_Equipment != 0) {
                obj = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Equipment + eq * 2))));
                is_eq = true;
            }
        }
        if (obj <= 0) return false;

        std::string title = LookupObjDisplayNameZh(obj);
        if (title.empty()) title = "物品";
        uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2)));
        uint16_t typ = shape & 0x3FFu;
        bool is_cont = IsContainerObjType(typ);
        bool locked = is_cont && IsContainerStrictlyLocked(obj);
        bool closed_unlocked = is_cont && IsContainerClosedUnlocked(obj);
        bool usable = IsUsableObjType(typ);
        bool equipable = IsEquipableObjType(typ);

        cm.open = true;
        cm.anchor_sx = sx;
        cm.anchor_sy = sy;
        cm.target_vx = vx;
        cm.target_vy = vy;
        cm.target_obj = obj;
        cm.is_map_target = false;
        cm.is_equip_slot = is_eq;
        cm.title = title;
        cm.sel_idx = 0;

        if (is_eq) {
            cm.items.push_back({"卸下裝備", "點選", 8, true, false});
            if (usable) cm.items.push_back({"使用", "U", 3, false, false});
            cm.items.push_back({"察看", "L", 6, false, false});
            cm.items.push_back({"丟棄至地面", "D", 9, false, false});
        } else {
            bool has_prim = false;
            if (is_cont && !locked) {
                std::string lbl;
                if (closed_unlocked) {
                    lbl = "掀開並檢視清單";
                } else {
                    auto kids = CollectDirectChildren(obj, false);
                    lbl = kids.empty() ? "開啟容器清單（空）"
                                       : ("開啟容器清單 (" + std::to_string(kids.size()) + ")");
                }
                cm.items.push_back({lbl, "清單", 2, true, false});
                has_prim = true;
                cm.items.push_back({"原版格內展開", "展開", 10, false, false});
            }
            if (usable) {
                cm.items.push_back({"使用", "U", 3, !has_prim, false});
                has_prim = true;
            }
            if (equipable) {
                cm.items.push_back({"裝備", "穿戴", 8, !has_prim, false});
                has_prim = true;
            }
            int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
            if (psz >= 2) {
                cm.items.push_back({"交給其他隊友", "I", 11, false, false});
            }
            cm.items.push_back({"察看", "L", 6, !has_prim, false});
            cm.items.push_back({"丟棄至地面", "D", 9, false, false});
        }
        return !cm.items.empty();
    }
    return false;
}

void ExecuteContextMenuAction(int cmd_id) {
    auto cm_copy = g_rt.ctx_menu;
    g_rt.ctx_menu.Close();
    if (g_rt.dgroup_seg == 0) return;

    int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
    switch (cmd_id) {
        case 1: /* Talk */
            U7StartMapActionWithWalk(0x1474 /* 't' */, cm_copy.target_vx, cm_copy.target_vy, 2, false);
            break;
        case 2: /* Open Container Loot & Stash Modal */
            if (!cm_copy.is_map_target) {
                OpenContainerModal(cm_copy.target_obj, false);
            } else {
                int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
                int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
                int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
                uint8_t in_cbt = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
                int dx = U7WrappedDelta(cm_copy.target_wx, int(map_x));
                int dy = U7WrappedDelta(cm_copy.target_wy, int(map_y));
                int dist = std::max(std::abs(dx), std::abs(dy));
                if (dist <= 1 || !g_rt.u7_autowalk_enabled || in_cbt != 0) {
                    OpenContainerModal(cm_copy.target_obj, true);
                } else {
                    auto &a = g_rt.u7.act;
                    if (a.walk_holding) Mouse_ButtonReleased(0);
                    a = RuntimeState::U7Action{};
                    a.stage = RuntimeState::U7ActStage::AutoWalk;
                    a.track_world = true;
                    a.target_wx = cm_copy.target_wx;
                    a.target_wy = cm_copy.target_wy;
                    a.target_wz = int(map_z);
                    a.desired_reach = 1;
                    a.last_map_x = int(map_x);
                    a.last_map_y = int(map_y);
                    a.open_container_on_arrive = cm_copy.target_obj;
                }
            }
            break;
        case 3: /* Use */
            if (cm_copy.is_map_target) {
                U7StartMapActionWithWalk(0x1675 /* 'u' */, cm_copy.target_vx, cm_copy.target_vy, 1, false);
            } else {
                U7StartAction(0x1675 /* 'u' */, cm_copy.target_vx, cm_copy.target_vy, false);
            }
            break;
        case 4: /* Get */
            U7StartMapGetForMember(cm_copy.target_vx, cm_copy.target_vy, active);
            break;
        case 5: /* Move (arms native Move destination cursor on target) */
            U7StartAction(0x326D /* 'm' */, cm_copy.target_vx, cm_copy.target_vy, false);
            break;
        case 6: /* Look */
            U7StartAction(0x266C /* 'l' */, cm_copy.target_vx, cm_copy.target_vy, false);
            break;
        case 7: /* Attack */
            U7StartAction(0x1E61 /* 'a' */, cm_copy.target_vx, cm_copy.target_vy, false);
            break;
        case 8: /* Equip / Unequip */
        case 10: /* Native open carried container */
            U7StartAction(0, cm_copy.target_vx, cm_copy.target_vy, false);
            break;
        case 9: { /* Drop from inventory (arms destination cursor on map) */
            auto &a = g_rt.u7.act;
            if (a.walk_holding) Mouse_ButtonReleased(0);
            a = RuntimeState::U7Action{};
            a.hotkey = 0x2064;
            a.use_drop_icon = true;
            a.x0 = cm_copy.target_vx;
            a.y0 = cm_copy.target_vy;
            a.has_pos2 = false;
            a.wait_frames = 0;
            a.timeout_frames = 20;
            a.stage = RuntimeState::U7ActStage::ClickDropIconMove;
            break;
        }
        case 11: { /* Open 2-Pane Party Trade Modal */
            int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
            if (psz > 8) psz = 8;
            if (cm_copy.is_map_target && cm_copy.target_obj >= 0 && cm_copy.target_obj < 256) {
                int target_pidx = -1;
                for (int i = 0; i < psz; ++i) {
                    if (int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)))) == cm_copy.target_obj) {
                        target_pidx = i;
                        break;
                    }
                }
                if (target_pidx > 0) {
                    OpenPartyTradeModal(0, target_pidx);
                } else {
                    OpenPartyTradeModal(active, -1);
                }
            } else {
                int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
                OpenPartyTradeModal(st_mem, -1);
            }
            break;
        }
        default:
            break;
    }
}

struct AimCandidate {
    int tx = 5, ty = 5, dist = 0;
    int16_t obj = -1;
    bool hostile = false;
};

std::vector<AimCandidate> CollectAimCandidates(int16_t pending_cmd, int select_range) {
    std::vector<AimCandidate> out;
    if (g_rt.dgroup_seg == 0 || select_range < 1) return out;
    int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
    int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
    int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
    int16_t actor = GetActiveActorObj();
    int ax = int(map_x), ay = int(map_y);
    if (actor >= 0 && actor < 256 && g_rt.prof.ds_ObjPos != 0) {
        PhysPt pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + actor * 3));
        uint8_t b0 = mem_readb(pt + 0), b1 = mem_readb(pt + 1), b2 = mem_readb(pt + 2);
        ax = (int(b0) | (int(b1) << 8)) & 0x3FF;
        ay = ((int(b1) | (int(b2) << 8)) >> 2) & 0x3FF;
    }

    std::vector<AimCandidate> hostiles;
    for (int ty = 1; ty <= 9; ++ty) {
        for (int tx = 0; tx <= 10; ++tx) {
            int wx = (tx + int(map_x) - 5) & 0x3FF;
            int wy = (ty + int(map_y) - 5) & 0x3FF;
            int dist = std::max(std::abs(U7WrappedDelta(wx, ax)), std::abs(U7WrappedDelta(wy, ay)));
            if (dist <= 0 || dist > select_range) continue;
            int16_t obj = FindTopHoverObjAtWorldTile(wx, wy, int(map_z));
            if (obj < 0 || obj == actor) continue;

            bool is_party = false;
            LookupObjDisplayNameZh(obj, &is_party);
            if (pending_cmd == 0x81 /* Attack */) {
                if (obj >= 256 || is_party) continue;
                uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + obj)));
                if ((nst & 0x10u) != 0) continue; /* dead */
                bool h = ((nst & 0x20u) != 0);
                AimCandidate c{tx, ty, dist, obj, h};
                if (h) hostiles.push_back(c);
                else out.push_back(c);
            } else if (pending_cmd == 0x82 /* Talk */) {
                if (obj >= 256) continue;
                uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + obj)));
                if ((nst & 0x10u) != 0 || ((nst & 0x20u) != 0 && !is_party)) continue;
                out.push_back({tx, ty, dist, obj, false});
            } else if (pending_cmd == 0x84 /* Get */) {
                if (obj < 256 || !IsTakeableMapObj(obj)) continue;
                out.push_back({tx, ty, dist, obj, false});
            } else if (pending_cmd == 0x87 /* Use */) {
                if (obj < 256) continue;
                uint16_t typ = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + obj * 2))) & 0x3FFu;
                if (!IsUsableObjType(typ) && !IsContainerObjType(typ)) continue;
                out.push_back({tx, ty, dist, obj, false});
            } else {
                out.push_back({tx, ty, dist, obj, false});
            }
        }
    }
    if (pending_cmd == 0x81 && !hostiles.empty()) {
        out = std::move(hostiles);
    }
    std::sort(out.begin(), out.end(), [](const AimCandidate &a, const AimCandidate &b) {
        if (a.dist != b.dist) return a.dist < b.dist;
        if (a.ty != b.ty) return a.ty < b.ty;
        return a.tx < b.tx;
    });
    return out;
}

bool CycleAimTarget(int delta, bool only_if_hostile = false) {
    if (g_rt.dgroup_seg == 0 || g_rt.prof.ds_SelectMode == 0) return false;
    uint8_t sel_mode = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode));
    int8_t sel_range = int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 3))));
    int16_t pending_cmd = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
    if (sel_mode != 1 || sel_range < 1) return false;

    auto cands = CollectAimCandidates(pending_cmd, int(sel_range));
    if (cands.empty()) return false;
    if (only_if_hostile && !cands[0].hostile) return false;

    int cur_ax = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 1)))));
    int cur_ay = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 2)))));
    int cur_idx = -1;
    for (int i = 0; i < int(cands.size()); ++i) {
        if (cands[size_t(i)].tx == cur_ax && cands[size_t(i)].ty == cur_ay) {
            cur_idx = i;
            break;
        }
    }
    int n = int(cands.size());
    int next_idx = (cur_idx >= 0) ? ((cur_idx + delta + n) % n) : ((delta >= 0) ? 0 : (n - 1));
    mem_writeb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 1)), uint8_t(cands[size_t(next_idx)].tx));
    mem_writeb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 2)), uint8_t(cands[size_t(next_idx)].ty));
    if (g_rt.prof.ds_VisibilityDirty != 0) {
        mem_writew(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_VisibilityDirty), 1);
    }
    return true;
}

void WOU_ZH_TickAndDrawContextAndContainer32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return;
    if (g_rt.esc_menu.IsOpen()) {
        g_rt.ctx_menu.Close();
        return;
    }
    /* Auto-close on conversation or text input */
    bool in_conv = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0);
    bool in_gets = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0);
    if (in_conv || in_gets) {
        g_rt.ctx_menu.Close();
        g_rt.cont_modal.Close();
        g_rt.trade_modal.Close();
        g_rt.party_modal.Close();
        g_rt.prev_select_mode = 0;
        return;
    }

    int bd_t = std::max(1, scale_factor / 2);

    /* ---- 0. Tactical High-Res Aim Reticle & Auto-Lock (SelectMode == 1, MouseMode != 0) ---- */
    if (g_rt.prof.ds_SelectMode != 0 && !g_rt.ctx_menu.open && !g_rt.cont_modal.open && !g_rt.trade_modal.open && !g_rt.party_modal.open) {
        uint8_t sel_mode = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode));
        int16_t mouse_mode = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
        int16_t pending_cmd = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
        int8_t sel_range = int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 3))));
        bool idle_act = (g_rt.u7.act.stage == RuntimeState::U7ActStage::Idle);

        /* Auto-lock onto closest visible hostile when entering Attack aiming mode */
        if (g_rt.prev_select_mode == 0 && sel_mode == 1 && mouse_mode != 0 &&
            pending_cmd == 0x81 && sel_range >= 1 && idle_act) {
            CycleAimTarget(+1, true);
        }
        g_rt.prev_select_mode = sel_mode;

        if (sel_mode == 1 && mouse_mode != 0 && idle_act) {
            g_rt.aim_pulse_tick++;
            int aim_x = std::max(0, std::min(10, int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 1)))))));
            int aim_y = std::max(1, std::min(9, int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_SelectMode + 2)))))));
            int map_x0 = int(8 * sx), map_y0 = int(16 * sy);
            int map_x1 = int(168 * sx), map_y1 = int(160 * sy);

            int tx0 = std::max(map_x0, int((aim_x * 16) * sx));
            int ty0 = std::max(map_y0, int((aim_y * 16) * sy));
            int tx1 = std::min(map_x1, int(((aim_x + 1) * 16) * sx));
            int ty1 = std::min(map_y1, int(((aim_y + 1) * 16) * sy));
            int tw = tx1 - tx0, th = ty1 - ty0;

            bool is_atk = (pending_cmd == 0x81);
            bool pulse = ((g_rt.aim_pulse_tick / 12) & 1u) == 0;
            uint8_t cr = is_atk ? (pulse ? 255 : 226) : (pulse ? 255 : 232);
            uint8_t cg = is_atk ? (pulse ? 96  : 64)  : (pulse ? 222 : 186);
            uint8_t cb = is_atk ? (pulse ? 84  : 58)  : (pulse ? 104 : 74);

            if (tw >= 6 && th >= 6) {
                int bt = std::max(2, scale_factor);
                int arm = std::max(4, std::min(tw, th) / 3);
                /* Outer dark shadow + crisp corner reticle brackets */
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx0 - 1, ty0 - 1, tw + 2, th + 2, 1, 18, 14, 10, rs, gs, bs);
                /* Top-left */
                FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty0, arm, bt, cr, cg, cb, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty0, bt, arm, cr, cg, cb, rs, gs, bs);
                /* Top-right */
                FillRect32(out_base, out_w, out_h, out_pitch, tx1 - arm, ty0, arm, bt, cr, cg, cb, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, tx1 - bt, ty0, bt, arm, cr, cg, cb, rs, gs, bs);
                /* Bottom-left */
                FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty1 - bt, arm, bt, cr, cg, cb, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, tx0, ty1 - arm, bt, arm, cr, cg, cb, rs, gs, bs);
                /* Bottom-right */
                FillRect32(out_base, out_w, out_h, out_pitch, tx1 - arm, ty1 - bt, arm, bt, cr, cg, cb, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, tx1 - bt, ty1 - arm, bt, arm, cr, cg, cb, rs, gs, bs);
            }

            /* Target Name & Key Hint Banner (auto-placed away from aim_y so it never covers target) */
            int16_t map_x = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
            int16_t map_y = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
            int16_t map_z = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
            int wx = (aim_x + int(map_x) - 5) & 0x3FF;
            int wy = (aim_y + int(map_y) - 5) & 0x3FF;
            int16_t tobj = FindTopHoverObjAtWorldTile(wx, wy, int(map_z));

            const char *cmd_zh = "目標";
            if (pending_cmd == 0x81) cmd_zh = "攻擊瞄準";
            else if (pending_cmd == 0x82) cmd_zh = "交談對象";
            else if (pending_cmd == 0x83) cmd_zh = "察看目標";
            else if (pending_cmd == 0x84) cmd_zh = "拾取目標";
            else if (pending_cmd == 0x85) cmd_zh = "丟棄位置";
            else if (pending_cmd == 0x86) cmd_zh = "搬移目標";
            else if (pending_cmd == 0x87) cmd_zh = "使用目標";

            std::string tname = (tobj >= 0) ? LookupObjDisplayNameZh(tobj) : "";
            if (tname.empty()) tname = (tobj >= 0) ? ((tobj < 256) ? "人物" : "物件") : "空地";
            std::string banner = std::string(cmd_zh) + "：" + tname;
            if (tobj >= 0 && tobj < 256 && g_rt.prof.ds_HitPoints != 0) {
                int hp = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + tobj))));
                uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + tobj)));
                if ((nst & 0x10u) == 0 && hp > 0) {
                    banner += " (HP " + std::to_string(hp) + ")";
                }
            }

            int bw = map_x1 - map_x0;
            int bh = int(12 * sy);
            int by_top = (aim_y <= 3) ? (map_y1 - bh) : map_y0;
            int by_hint = (aim_y <= 3) ? map_y0 : (map_y1 - bh);
            int bfpx = std::max(9, 4 * scale_factor + scale_factor / 2);

            FillRectAlpha32(out_base, out_w, out_h, out_pitch, map_x0, by_top, bw, bh, 18, 14, 12, 212, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, map_x0, by_top, bw, bh, 1, cr, cg, cb, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, map_x0 + int(4 * sx), by_top, bw - int(8 * sx), bh,
                                  bfpx, banner.c_str(), 1, 255, 240, 198, rs, gs, bs);

            FillRectAlpha32(out_base, out_w, out_h, out_pitch, map_x0, by_hint, bw, bh, 16, 14, 12, 192, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, map_x0 + int(2 * sx), by_hint, bw - int(4 * sx), bh,
                                  std::max(8, 4 * scale_factor),
                                  g_rt.gamepad.mode_active
                                      ? ((sel_range >= 1) ? "[左搖桿]移格 · [LB/RB]切鎖定 · [A]確認 · [B]取消"
                                                          : "[左搖桿]指定相鄰格 · [B]取消")
                                      : ((sel_range >= 1) ? "方向鍵移格 · Q 切換鎖定 · E/Enter 確認 · Esc 取消"
                                                          : "按方向鍵指定相鄰格 · Esc 取消"),
                                  1, 212, 198, 164, rs, gs, bs);
        }
    } else {
        g_rt.prev_select_mode = 0;
    }

    /* ---- 1. Floating Context Menu ---- */
    if (g_rt.ctx_menu.open && !g_rt.ctx_menu.items.empty()) {
        auto &cm = g_rt.ctx_menu;
        cm.hitboxes.clear();

        int title_px = std::max(11, 5 * scale_factor + scale_factor / 2);
        int item_px  = std::max(11, 5 * scale_factor + scale_factor / 2);
        int hint_px  = std::max(9,  4 * scale_factor + scale_factor / 2);

        auto measure_w = [&](int fpx, const std::string &s) -> int {
            int w = 0;
            std::vector<uint32_t> cps;
            if (DecodeUtf8Strict(s, cps)) {
                for (uint32_t cp : cps) w += g_rt.font.GetGlyph(fpx, cp).advance_px;
            }
            return w;
        };

        int max_w = measure_w(title_px, cm.title) + int(16 * sx);
        for (const auto &it : cm.items) {
            int rw = measure_w(item_px, it.label) + measure_w(hint_px, it.key_hint) + int(22 * sx);
            if (rw > max_w) max_w = rw;
        }
        int box_w = std::max(int(72 * sx), std::min(int(142 * sx), max_w));
        int hdr_h = int(14 * sy);
        int row_h = int(14 * sy);
        int pad_y = int(3 * sy);
        int box_h = hdr_h + pad_y * 2 + int(cm.items.size()) * row_h;

        /* Position right next to cursor, clamped cleanly inside output surface */
        int bx = cm.anchor_sx + int(6 * sx);
        int by = cm.anchor_sy - int(4 * sy);
        if (bx + box_w > int(out_w) - 6) bx = cm.anchor_sx - box_w - int(6 * sx);
        if (bx < 4) bx = 4;
        if (by + box_h > int(out_h) - 4) by = int(out_h) - box_h - 4;
        if (by < 4) by = 4;
        cm.box_x0 = bx; cm.box_y0 = by; cm.box_x1 = bx + box_w; cm.box_y1 = by + box_h;

        /* Highlight targeted map tile cleanly while context menu is open */
        if (cm.is_map_target && U7IsInMapView(cm.target_vx, cm.target_vy)) {
            int tvx0 = (cm.target_vx >> 4) << 4;
            int tvy0 = (cm.target_vy >> 4) << 4;
            int tx0 = int(tvx0 * sx);
            int ty0 = int(tvy0 * sy);
            int tw  = int(16 * sx);
            int th  = int(16 * sy);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx0 - 1, ty0 - 1, tw + 2, th + 2,
                             std::max(1, scale_factor / 2), 20, 14, 10, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx0, ty0, tw, th,
                             std::max(1, scale_factor / 2), 246, 206, 104, rs, gs, bs);
        }

        /* Drop shadow + panel body + gold frame */
        FillRectAlpha32(out_base, out_w, out_h, out_pitch, bx + 4, by + 4, box_w, box_h, 0, 0, 0, 128, rs, gs, bs);
        FillRectAlpha32(out_base, out_w, out_h, out_pitch, bx, by, box_w, box_h, 24, 20, 16, 244, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, bx + bd_t, by + bd_t, box_w - 2 * bd_t, hdr_h, 48, 36, 22, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, box_w, box_h, bd_t, 212, 174, 88, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, bx + bd_t, by + hdr_h, box_w - 2 * bd_t, 1, 126, 98, 52, rs, gs, bs);

        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              bx + int(6 * sx), by, box_w - int(12 * sx), hdr_h,
                              title_px, cm.title.c_str(), 0, 255, 226, 134, rs, gs, bs);

        int pad_x = int(6 * sx);
        for (size_t i = 0; i < cm.items.size(); ++i) {
            const auto &it = cm.items[i];
            int ry = by + hdr_h + pad_y + int(i) * row_h;
            bool hov = (g_rt.mouse_surf_x >= bx + 2 && g_rt.mouse_surf_x < bx + box_w - 2 &&
                        g_rt.mouse_surf_y >= ry && g_rt.mouse_surf_y < ry + row_h);
            bool hi = hov || (cm.sel_idx == int(i));
            if (hi) {
                uint8_t hr = it.danger ? 104 : 84;
                uint8_t hg = it.danger ? 32  : 62;
                uint8_t hb = it.danger ? 28  : 26;
                FillRect32(out_base, out_w, out_h, out_pitch, bx + bd_t + 1, ry + 1,
                           box_w - 2 * bd_t - 2, row_h - 2, hr, hg, hb, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, bx + bd_t + 1, ry + 1,
                           std::max(2, scale_factor), row_h - 2,
                           it.danger ? 242 : 244, it.danger ? 96 : 204, it.danger ? 82 : 96, rs, gs, bs);
            }
            uint8_t fr = it.danger ? (hi ? 255 : 238) : (hi ? 255 : (it.primary ? 250 : 228));
            uint8_t fg = it.danger ? (hi ? 176 : 124) : (hi ? 244 : (it.primary ? 228 : 218));
            uint8_t fb = it.danger ? (hi ? 168 : 112) : (hi ? 196 : (it.primary ? 148 : 196));
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  bx + pad_x, ry, box_w - pad_x * 2, row_h,
                                  item_px, it.label.c_str(), 0, fr, fg, fb, rs, gs, bs);
            if (!it.key_hint.empty()) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      bx + pad_x, ry, box_w - pad_x * 2, row_h,
                                      hint_px, it.key_hint.c_str(), 2,
                                      hi ? 236 : 148, hi ? 206 : 134, hi ? 132 : 110, rs, gs, bs);
            }
            cm.hitboxes.push_back({bx + 2, ry, bx + box_w - 2, ry + row_h, it.cmd_id});
        }
    }

    /* ---- 2. 2-Pane Container Loot & Stash Modal ---- */
    if (g_rt.cont_modal.open && g_rt.cont_modal.container_obj >= 0) {
        auto &cm = g_rt.cont_modal;
        if (cm.toast_frames > 0) {
            cm.toast_frames--;
            if (cm.toast_frames == 0) cm.toast_msg.clear();
        }
        /* Validate container still exists */
        uint16_t cshape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + cm.container_obj * 2)));
        if ((cshape & 0x3FFu) == 0) {
            cm.Close();
            return;
        }
        uint16_t ctyp = cshape & 0x3FFu;

        /* Tick chained Take-All while U7 action executor is idle */
        if (cm.take_all_active && g_rt.u7.act.stage == RuntimeState::U7ActStage::Idle) {
            if (cm.take_all_cooldown > 0) {
                cm.take_all_cooldown--;
            } else {
                auto kids = CollectDirectChildren(cm.container_obj, false);
                int16_t next_item = -1;
                for (int16_t k : kids) {
                    if (!cm.is_map_container || IsTakeableMapObj(k)) {
                        next_item = k;
                        break;
                    }
                }
                if (next_item < 0) {
                    cm.take_all_active = false;
                    ContainerShowToast("✓ 已拿取容器內所有物品");
                } else {
                    if (ContainerTakeItem(next_item)) {
                        cm.take_all_cooldown = 1;
                    } else {
                        cm.take_all_active = false;
                    }
                }
            }
        }

        cm.hitboxes.clear();

        /* Soft dim backdrop */
        FillRectAlpha32(out_base, out_w, out_h, out_pitch, 0, 0, int(out_w), int(out_h), 0, 0, 0, 124, rs, gs, bs);

        int px0 = int(12 * sx), py0 = int(8 * sy), pw = int(296 * sx), ph = int(184 * sy);
        cm.panel_x0 = px0; cm.panel_y0 = py0; cm.panel_x1 = px0 + pw; cm.panel_y1 = py0 + ph;

        FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 24, 20, 16, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, bd_t, 212, 174, 88, rs, gs, bs);

        auto cont_items = CollectDirectChildren(cm.container_obj, false);
        std::string cname = LookupObjDisplayNameZh(cm.container_obj);
        if (cname.empty()) cname = "容器";
        char hdr_buf[128];
        snprintf(hdr_buf, sizeof(hdr_buf), "容器內容清單 — %s（%zu/16）", cname.c_str(), cont_items.size());

        int hdr_h = int(15 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + bd_t, pw - 2 * bd_t, hdr_h, 46, 35, 22, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + hdr_h, pw - 2 * bd_t, 1, 136, 106, 56, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              px0 + int(8 * sx), py0, pw - int(54 * sx), hdr_h,
                              std::max(12, 6 * scale_factor), hdr_buf, 0, 255, 228, 142, rs, gs, bs);

        /* Close button */
        int clw = int(38 * sx), clh = int(12 * sy);
        int clx = px0 + pw - clw - int(5 * sx), cly = py0 + int(2 * sy);
        bool cl_hov = (g_rt.mouse_surf_x >= clx && g_rt.mouse_surf_x < clx + clw &&
                       g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
        FillRect32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                   cl_hov ? 96 : 56, cl_hov ? 44 : 36, cl_hov ? 34 : 26, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh, 1,
                         cl_hov ? 242 : 146, cl_hov ? 172 : 118, cl_hov ? 112 : 70, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                              std::max(10, 5 * scale_factor), "× 關閉", 1, 248, 228, 186, rs, gs, bs);
        cm.hitboxes.push_back({clx, cly, clx + clw, cly + clh, 900});

        /* Party Member Recipient Strip */
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1 || psz > 8) psz = 1;
        if (cm.recipient_member < 0 || cm.recipient_member >= psz) cm.recipient_member = 0;

        int bar_y = py0 + int(18 * sy);
        int bar_h = int(14 * sy);
        int bar_x = px0 + int(6 * sx);
        int bar_w = pw - int(12 * sx);
        int gap_x = int(3 * sx);
        int tab_w = (bar_w - gap_x * (psz - 1)) / psz;
        int pfpx = std::max(9, 4 * scale_factor + scale_factor / 2);
        for (int i = 0; i < psz; ++i) {
            int tx = bar_x + i * (tab_w + gap_x);
            uint8_t pnpc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
            std::string pnm = ReadPartyMemberNameZh(i);
            if (pnm.empty()) pnm = "隊員" + std::to_string(i + 1);
            int cur_st = (ComputeActorWeightTenths(pnpc) + 5) / 10;
            int max_st = std::max(1, int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + pnpc)))) * 2);
            bool sel = (i == cm.recipient_member);
            bool hov = (g_rt.mouse_surf_x >= tx && g_rt.mouse_surf_x < tx + tab_w &&
                        g_rt.mouse_surf_y >= bar_y && g_rt.mouse_surf_y < bar_y + bar_h);
            FillRect32(out_base, out_w, out_h, out_pitch, tx, bar_y, tab_w, bar_h,
                       sel ? 86 : (hov ? 54 : 34), sel ? 64 : (hov ? 44 : 28), sel ? 26 : (hov ? 26 : 21), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx, bar_y, tab_w, bar_h,
                             sel ? bd_t : 1, sel ? 242 : 96, sel ? 202 : 78, sel ? 98 : 50, rs, gs, bs);
            char plbl[96];
            snprintf(plbl, sizeof(plbl), "%s %d/%ds", pnm.c_str(), cur_st, max_st);
            bool heavy = (cur_st * 100 >= max_st * 85);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, tx + 2, bar_y, tab_w - 4, bar_h,
                                  pfpx, plbl, 1,
                                  heavy ? 248 : (sel ? 255 : 214),
                                  heavy ? 148 : (sel ? 242 : 204),
                                  heavy ? 114 : (sel ? 178 : 178), rs, gs, bs);
            cm.hitboxes.push_back({tx, bar_y, tx + tab_w, bar_y + bar_h, 910 + i});
        }

        /* Two Side-by-Side Panes: Left = Container Contents (Take), Right = Recipient Backpack (Deposit) */
        int pane_y = py0 + int(34 * sy);
        int pane_h = int(122 * sy);
        int pane_gap = int(6 * sx);
        int pane_w = (bar_w - pane_gap) / 2;
        int lp_x = bar_x;
        int rp_x = bar_x + pane_w + pane_gap;
        int sub_h = int(12 * sy);
        int list_y = pane_y + sub_h + int(2 * sy);
        int row_h = int(12 * sy);
        const int kVisRows = 7;
        int sfpx = std::max(10, 5 * scale_factor + scale_factor / 4);
        int rfpx = std::max(10, 5 * scale_factor);
        int bfpx = std::max(9,  4 * scale_factor + scale_factor / 2);

        /* ---- LEFT PANE: Container Items ---- */
        FillRect32(out_base, out_w, out_h, out_pitch, lp_x, pane_y, pane_w, pane_h, 20, 17, 14, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, lp_x, pane_y, pane_w, pane_h,
                         !cm.focus_right ? bd_t : 1,
                         !cm.focus_right ? 236 : 118, !cm.focus_right ? 194 : 94, !cm.focus_right ? 96 : 54, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 1, pane_y + 1, pane_w - 2, sub_h, 38, 30, 20, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + int(5 * sx), pane_y, pane_w - int(10 * sx), sub_h,
                              sfpx, "箱內物品（Enter / 點「拿取」）", 0, 246, 214, 134, rs, gs, bs);

        if (cont_items.empty()) {
            cm.left_sel = 0;
        } else {
            if (cm.left_sel < 0) cm.left_sel = 0;
            if (cm.left_sel >= int(cont_items.size())) cm.left_sel = int(cont_items.size()) - 1;
        }
        int max_lscroll = std::max(0, int(cont_items.size()) - kVisRows);
        if (cm.left_scroll > max_lscroll) cm.left_scroll = max_lscroll;
        if (cm.left_scroll < 0) cm.left_scroll = 0;

        if (cont_items.empty()) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x, list_y + int(18 * sy), pane_w, int(24 * sy),
                                  rfpx, "（此容器目前是空的）", 1, 148, 136, 116, rs, gs, bs);
        } else {
            int btn_w = int(28 * sx);
            int wt_w  = int(24 * sx);
            for (int r = 0; r < kVisRows; ++r) {
                int idx = cm.left_scroll + r;
                if (idx >= int(cont_items.size())) break;
                int16_t item = cont_items[size_t(idx)];
                int ry = list_y + r * row_h;
                bool kbd_sel = (!cm.focus_right && idx == cm.left_sel);
                if (kbd_sel) {
                    FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, pane_w - 4, row_h, 66, 50, 24, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, std::max(2, scale_factor), row_h, 244, 204, 96, rs, gs, bs);
                } else if (r & 1) {
                    FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, pane_w - 4, row_h, 26, 22, 17, rs, gs, bs);
                }
                std::string inm = LookupObjDisplayNameZh(item);
                if (inm.empty()) inm = "物品";
                uint16_t ish = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item * 2)));
                uint16_t ityp = ish & 0x3FFu;
                if (IsStackableObjType(ityp) && g_rt.prof.ds_Amount != 0) {
                    int qty = int(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + item * 2))) & 0xFFu);
                    if (qty > 1) inm += " x" + std::to_string(qty);
                }
                std::string wstr = FormatWeightTenthsZh(GetGuestObjWeightTenths(item));
                int name_w = pane_w - btn_w - wt_w - int(10 * sx);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + int(4 * sx), ry, name_w, row_h,
                                      rfpx, inm.c_str(), 0, 238, 228, 206, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + int(4 * sx) + name_w, ry, wt_w, row_h,
                                      bfpx, wstr.c_str(), 2, 166, 152, 128, rs, gs, bs);

                int bx = lp_x + pane_w - btn_w - int(3 * sx);
                int by = ry + 1, bh = row_h - 2;
                bool bhov = (g_rt.mouse_surf_x >= bx && g_rt.mouse_surf_x < bx + btn_w &&
                             g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
                FillRect32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                           bhov ? 98 : 56, bhov ? 74 : 44, bhov ? 28 : 22, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh, 1,
                                 bhov ? 244 : 152, bhov ? 204 : 122, bhov ? 98 : 66, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                                      bfpx, "拿取", 1, bhov ? 255 : 244, bhov ? 244 : 222, bhov ? 186 : 158, rs, gs, bs);
                cm.hitboxes.push_back({bx, by, bx + btn_w, by + bh, 1000 + int(item)});
            }
        }

        /* Left Pane Footer: Take All + Scroll Arrows */
        int lf_y = pane_y + pane_h - int(16 * sy);
        int lf_h = int(13 * sy);
        if (!cont_items.empty()) {
            int taw = int(58 * sx);
            int tax = lp_x + int(4 * sx);
            bool tahov = (g_rt.mouse_surf_x >= tax && g_rt.mouse_surf_x < tax + taw &&
                          g_rt.mouse_surf_y >= lf_y && g_rt.mouse_surf_y < lf_y + lf_h);
            FillRect32(out_base, out_w, out_h, out_pitch, tax, lf_y, taw, lf_h,
                       tahov ? 102 : 66, tahov ? 78 : 52, tahov ? 28 : 22, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tax, lf_y, taw, lf_h, 1,
                             tahov ? 248 : 196, tahov ? 210 : 158, tahov ? 104 : 78, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, tax, lf_y, taw, lf_h,
                                  bfpx, cm.take_all_active ? "拿取中……" : "全部拿取 (A)", 1,
                                  255, 242, 182, rs, gs, bs);
            cm.hitboxes.push_back({tax, lf_y, tax + taw, lf_y + lf_h, 950});
        }
        if (max_lscroll > 0) {
            int sw = int(16 * sx);
            int ux = lp_x + pane_w - sw * 2 - int(6 * sx);
            int dx_p = lp_x + pane_w - sw - int(4 * sx);
            FillRect32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, 42, 34, 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, 1, 118, 94, 54, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, bfpx, "▲", 1, 224, 206, 168, rs, gs, bs);
            cm.hitboxes.push_back({ux, lf_y, ux + sw, lf_y + lf_h, 960});
            FillRect32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, 42, 34, 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, 1, 118, 94, 54, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, bfpx, "▼", 1, 224, 206, 168, rs, gs, bs);
            cm.hitboxes.push_back({dx_p, lf_y, dx_p + sw, lf_y + lf_h, 961});
        }

        /* ---- RIGHT PANE: Recipient Backpack (Reverse Deposit) ---- */
        FillRect32(out_base, out_w, out_h, out_pitch, rp_x, pane_y, pane_w, pane_h, 20, 17, 14, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rp_x, pane_y, pane_w, pane_h,
                         cm.focus_right ? bd_t : 1,
                         cm.focus_right ? 124 : 96, cm.focus_right ? 216 : 118, cm.focus_right ? 196 : 108, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, rp_x + 1, pane_y + 1, pane_w - 2, sub_h, 24, 36, 34, rs, gs, bs);

        uint8_t rec_npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + cm.recipient_member)));
        std::string rec_nm = ReadPartyMemberNameZh(cm.recipient_member);
        if (rec_nm.empty()) rec_nm = "隊員";
        std::string rhdr = rec_nm + " 背包（反向存入）";
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x + int(5 * sx), pane_y, pane_w - int(10 * sx), sub_h,
                              sfpx, rhdr.c_str(), 0, 164, 232, 214, rs, gs, bs);

        bool can_dep_cont = CanDepositIntoContainerType(ctyp);
        auto bag_items = CollectDirectChildren(int16_t(rec_npc), true);
        if (bag_items.empty()) {
            cm.right_sel = 0;
        } else {
            if (cm.right_sel < 0) cm.right_sel = 0;
            if (cm.right_sel >= int(bag_items.size())) cm.right_sel = int(bag_items.size()) - 1;
        }
        int max_rscroll = std::max(0, int(bag_items.size()) - kVisRows);
        if (cm.right_scroll > max_rscroll) cm.right_scroll = max_rscroll;
        if (cm.right_scroll < 0) cm.right_scroll = 0;

        if (!can_dep_cont) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x + int(6 * sx), list_y + int(18 * sy),
                                  pane_w - int(12 * sx), int(24 * sy),
                                  rfpx, "（此容器僅供取出，無法存入）", 1, 156, 142, 124, rs, gs, bs);
        } else if (bag_items.empty()) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x, list_y + int(18 * sy), pane_w, int(24 * sy),
                                  rfpx, "（背包中沒有可存入的物品）", 1, 148, 136, 116, rs, gs, bs);
        } else {
            int btn_w = int(28 * sx);
            int wt_w  = int(24 * sx);
            for (int r = 0; r < kVisRows; ++r) {
                int idx = cm.right_scroll + r;
                if (idx >= int(bag_items.size())) break;
                int16_t item = bag_items[size_t(idx)];
                int ry = list_y + r * row_h;
                bool kbd_sel = (cm.focus_right && idx == cm.right_sel);
                if (kbd_sel) {
                    FillRect32(out_base, out_w, out_h, out_pitch, rp_x + 2, ry, pane_w - 4, row_h, 28, 60, 54, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, rp_x + 2, ry, std::max(2, scale_factor), row_h, 124, 224, 202, rs, gs, bs);
                } else if (r & 1) {
                    FillRect32(out_base, out_w, out_h, out_pitch, rp_x + 2, ry, pane_w - 4, row_h, 24, 24, 22, rs, gs, bs);
                }
                std::string inm = LookupObjDisplayNameZh(item);
                if (inm.empty()) inm = "物品";
                uint16_t ish = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item * 2)));
                uint16_t ityp = ish & 0x3FFu;
                if (IsStackableObjType(ityp) && g_rt.prof.ds_Amount != 0) {
                    int qty = int(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + item * 2))) & 0xFFu);
                    if (qty > 1) inm += " x" + std::to_string(qty);
                }
                std::string wstr = FormatWeightTenthsZh(GetGuestObjWeightTenths(item));
                bool ok_put = CanPutItemInContainer(cm.container_obj, item);
                int name_w = pane_w - btn_w - wt_w - int(10 * sx);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x + int(4 * sx), ry, name_w, row_h,
                                      rfpx, inm.c_str(), 0,
                                      ok_put ? 230 : 138, ok_put ? 232 : 132, ok_put ? 220 : 120, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x + int(4 * sx) + name_w, ry, wt_w, row_h,
                                      bfpx, wstr.c_str(), 2, 152, 162, 154, rs, gs, bs);

                int bx = rp_x + pane_w - btn_w - int(3 * sx);
                int by = ry + 1, bh = row_h - 2;
                bool bhov = ok_put && (g_rt.mouse_surf_x >= bx && g_rt.mouse_surf_x < bx + btn_w &&
                                       g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
                FillRect32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                           !ok_put ? 28 : (bhov ? 42 : 28),
                           !ok_put ? 24 : (bhov ? 88 : 56),
                           !ok_put ? 22 : (bhov ? 78 : 52), rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh, 1,
                                 !ok_put ? 64 : (bhov ? 132 : 76),
                                 !ok_put ? 58 : (bhov ? 224 : 148),
                                 !ok_put ? 52 : (bhov ? 198 : 134), rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                                      bfpx, "存入", 1,
                                      !ok_put ? 112 : (bhov ? 232 : 178),
                                      !ok_put ? 106 : (bhov ? 255 : 238),
                                      !ok_put ? 98  : (bhov ? 242 : 220), rs, gs, bs);
                if (ok_put) {
                    cm.hitboxes.push_back({bx, by, bx + btn_w, by + bh, 3000 + int(item)});
                }
            }
        }
        if (can_dep_cont && max_rscroll > 0) {
            int sw = int(16 * sx);
            int ux = rp_x + pane_w - sw * 2 - int(6 * sx);
            int dx_p = rp_x + pane_w - sw - int(4 * sx);
            FillRect32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, 30, 40, 38, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, 1, 86, 128, 118, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ux, lf_y, sw, lf_h, bfpx, "▲", 1, 186, 232, 220, rs, gs, bs);
            cm.hitboxes.push_back({ux, lf_y, ux + sw, lf_y + lf_h, 970});
            FillRect32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, 30, 40, 38, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, 1, 86, 128, 118, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, dx_p, lf_y, sw, lf_h, bfpx, "▼", 1, 186, 232, 220, rs, gs, bs);
            cm.hitboxes.push_back({dx_p, lf_y, dx_p + sw, lf_y + lf_h, 971});
        }

        /* Selected Item Stats Inspector Strip */
        {
            int16_t ins_item = -1;
            int16_t ins_owner = int16_t(rec_npc);
            if (!cm.focus_right && cm.left_sel >= 0 && cm.left_sel < int(cont_items.size())) {
                ins_item = cont_items[size_t(cm.left_sel)];
            } else if (cm.focus_right && cm.right_sel >= 0 && cm.right_sel < int(bag_items.size())) {
                ins_item = bag_items[size_t(cm.right_sel)];
            } else if (!cont_items.empty()) {
                ins_item = cont_items[0];
            } else if (!bag_items.empty()) {
                ins_item = bag_items[0];
            }
            int info_y = pane_y + pane_h + int(2 * sy);
            int info_h = int(12 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, bar_x, info_y, bar_w, info_h, 30, 26, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bar_x, info_y, bar_w, info_h, 1, 108, 92, 58, rs, gs, bs);
            std::string stats = (ins_item >= 0) ? BuildItemStatsSummaryZh(ins_item, ins_owner) : "（選取物品可檢視傷害、防禦、彈藥與用途）";
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bar_x + int(5 * sx), info_y, bar_w - int(10 * sx), info_h,
                                  bfpx, stats.c_str(), 0, 246, 228, 168, rs, gs, bs);
        }

        /* Bottom Toast / Hint Bar */
        int fy = py0 + ph - int(13 * sy), fh = int(12 * sy);
        int ffpx = std::max(10, 5 * scale_factor);
        if (!cm.toast_msg.empty()) {
            bool ok_t = (cm.toast_msg.rfind("✓", 0) == 0);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx, cm.toast_msg.c_str(), 1,
                                  ok_t ? 168 : 252, ok_t ? 242 : 146, ok_t ? 174 : 118, rs, gs, bs);
        } else {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx,
                                  g_rt.gamepad.mode_active
                                      ? "方向鍵選取  ·  [A] 拿取或存入  ·  [Y] 全部拿取  ·  [LB/RB] 換隊員  ·  [B] 關閉"
                                      : "方向鍵選取  ·  Enter/E 拿取或存入  ·  A 全部拿取  ·  Q/R 換隊員  ·  Esc 關閉",
                                  1, 166, 152, 130, rs, gs, bs);
        }
    }

    /* ---- 3. 2-Pane Party Trade / Exchange Modal (Hotkey I) ---- */
    if (g_rt.trade_modal.open) {
        auto &tm = g_rt.trade_modal;
        if (tm.toast_frames > 0) {
            tm.toast_frames--;
            if (tm.toast_frames == 0) tm.toast_msg.clear();
        }
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1) {
            tm.Close();
            return;
        }
        if (psz > 8) psz = 8;
        if (psz < 2) tm.equip_view = true;
        if (tm.left_member < 0 || tm.left_member >= psz) tm.left_member = 0;
        if (psz >= 2 && (tm.right_member < 0 || tm.right_member >= psz || tm.right_member == tm.left_member)) {
            tm.right_member = (tm.left_member == 0) ? 1 : 0;
        }
        tm.hitboxes.clear();

        FillRectAlpha32(out_base, out_w, out_h, out_pitch, 0, 0, int(out_w), int(out_h), 0, 0, 0, 124, rs, gs, bs);

        int px0 = int(12 * sx), py0 = int(8 * sy), pw = int(296 * sx), ph = int(184 * sy);
        tm.panel_x0 = px0; tm.panel_y0 = py0; tm.panel_x1 = px0 + pw; tm.panel_y1 = py0 + ph;

        FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 24, 20, 16, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, bd_t, 212, 174, 88, rs, gs, bs);

        /* Header Bar */
        int hdr_h = int(15 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + bd_t, pw - 2 * bd_t, hdr_h, 46, 35, 22, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + hdr_h, pw - 2 * bd_t, 1, 136, 106, 56, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              px0 + int(8 * sx), py0, pw - int(146 * sx), hdr_h,
                              std::max(12, 6 * scale_factor),
                              tm.equip_view ? "背包與裝備管理" : "夥伴物品交換（雙向即時移交）", 0,
                              255, 228, 142, rs, gs, bs);

        /* Close button + Swap button + Equip View toggle button */
        int clw = int(38 * sx), clh = int(12 * sy);
        int clx = px0 + pw - clw - int(5 * sx), cly = py0 + int(2 * sy);
        int next_rx = clx;
        if (psz >= 2 && !tm.equip_view) {
            int sww = int(38 * sx), swx = next_rx - sww - int(4 * sx);
            bool sw_hov = (g_rt.mouse_surf_x >= swx && g_rt.mouse_surf_x < swx + sww &&
                           g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
            FillRect32(out_base, out_w, out_h, out_pitch, swx, cly, sww, clh,
                       sw_hov ? 82 : 48, sw_hov ? 64 : 38, sw_hov ? 26 : 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, swx, cly, sww, clh, 1,
                             sw_hov ? 242 : 146, sw_hov ? 202 : 118, sw_hov ? 98 : 70, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, swx, cly, sww, clh,
                                  std::max(10, 5 * scale_factor), "←→ 互換", 1, 248, 232, 184, rs, gs, bs);
            tm.hitboxes.push_back({swx, cly, swx + sww, cly + clh, 5001});
            next_rx = swx;
        }
        if (psz >= 2) {
            int eqw = int(46 * sx), eqx = next_rx - eqw - int(4 * sx);
            bool eq_hov = (g_rt.mouse_surf_x >= eqx && g_rt.mouse_surf_x < eqx + eqw &&
                           g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
            FillRect32(out_base, out_w, out_h, out_pitch, eqx, cly, eqw, clh,
                       tm.equip_view ? (eq_hov ? 46 : 32) : (eq_hov ? 82 : 48),
                       tm.equip_view ? (eq_hov ? 92 : 70) : (eq_hov ? 64 : 38),
                       tm.equip_view ? (eq_hov ? 82 : 64) : (eq_hov ? 26 : 24), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, eqx, cly, eqw, clh, 1,
                             tm.equip_view ? 124 : (eq_hov ? 242 : 146),
                             tm.equip_view ? 216 : (eq_hov ? 202 : 118),
                             tm.equip_view ? 196 : (eq_hov ? 98 : 70), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, eqx, cly, eqw, clh,
                                  std::max(10, 5 * scale_factor),
                                  tm.equip_view ? "夥伴交換 (G)" : "裝備欄 (G)", 1,
                                  248, 236, 194, rs, gs, bs);
            tm.hitboxes.push_back({eqx, cly, eqx + eqw, cly + clh, 5002});
            next_rx = eqx;
        }
        {
            int psw = int(46 * sx), psx = next_rx - psw - int(4 * sx);
            bool ps_hov = (g_rt.mouse_surf_x >= psx && g_rt.mouse_surf_x < psx + psw &&
                           g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
            FillRect32(out_base, out_w, out_h, out_pitch, psx, cly, psw, clh,
                       ps_hov ? 82 : 48, ps_hov ? 64 : 38, ps_hov ? 26 : 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, psx, cly, psw, clh, 1,
                             ps_hov ? 242 : 146, ps_hov ? 202 : 118, ps_hov ? 98 : 70, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, psx, cly, psw, clh,
                                  std::max(10, 5 * scale_factor), "隊伍狀態 (P)", 1, 248, 232, 184, rs, gs, bs);
            tm.hitboxes.push_back({psx, cly, psx + psw, cly + clh, 5003});
        }

        bool cl_hov = (g_rt.mouse_surf_x >= clx && g_rt.mouse_surf_x < clx + clw &&
                       g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
        FillRect32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                   cl_hov ? 96 : 56, cl_hov ? 44 : 36, cl_hov ? 34 : 26, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh, 1,
                         cl_hov ? 242 : 146, cl_hov ? 172 : 118, cl_hov ? 112 : 70, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                              std::max(10, 5 * scale_factor), "× 關閉", 1, 248, 228, 186, rs, gs, bs);
        tm.hitboxes.push_back({clx, cly, clx + clw, cly + clh, 5000});

        int bar_x = px0 + int(6 * sx);
        int bar_w = pw - int(12 * sx);
        int pane_y = py0 + int(18 * sy);
        int pane_h = int(138 * sy);
        int pane_gap = int(6 * sx);
        int pane_w = (bar_w - pane_gap) / 2;
        int16_t hover_item = -1, hover_owner = -1;
        int16_t kbd_item = -1, kbd_owner = -1;

        auto draw_member_pane = [&](bool is_left, int pane_x) {
            int mem_idx = is_left ? tm.left_member : tm.right_member;
            int &scroll = is_left ? tm.left_scroll : tm.right_scroll;
            int &sel_idx = is_left ? tm.left_sel : tm.right_sel;
            bool pane_focused = (is_left ? !tm.focus_right : tm.focus_right);
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx)));
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
            bool dead = (nst & 0x10u) != 0;

            /* Pane Frame (brighter thick border on keyboard-focused pane) */
            FillRect32(out_base, out_w, out_h, out_pitch, pane_x, pane_y, pane_w, pane_h, 20, 17, 14, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, pane_x, pane_y, pane_w, pane_h,
                             pane_focused ? bd_t : 1,
                             pane_focused ? (is_left ? 242 : 124) : (is_left ? 124 : 92),
                             pane_focused ? (is_left ? 202 : 216) : (is_left ? 98 : 122),
                             pane_focused ? (is_left ? 98  : 196) : (is_left ? 56 : 112), rs, gs, bs);

            /* Member Selector Strip inside Pane */
            int sel_y = pane_y + int(2 * sy);
            int sel_h = int(13 * sy);
            int sel_x = pane_x + int(3 * sx);
            int sel_w = pane_w - int(6 * sx);
            int sgap = int(2 * sx);
            int tab_w = (sel_w - sgap * (psz - 1)) / psz;
            int tfpx = std::max(9, 4 * scale_factor + scale_factor / 2);
            for (int i = 0; i < psz; ++i) {
                int tx = sel_x + i * (tab_w + sgap);
                std::string pnm = ReadPartyMemberNameZh(i);
                if (pnm.empty()) pnm = "隊員" + std::to_string(i + 1);
                bool active = (i == mem_idx);
                bool other = (!tm.equip_view && i == (is_left ? tm.right_member : tm.left_member));
                bool hov = (g_rt.mouse_surf_x >= tx && g_rt.mouse_surf_x < tx + tab_w &&
                            g_rt.mouse_surf_y >= sel_y && g_rt.mouse_surf_y < sel_y + sel_h);
                uint8_t br = active ? (is_left ? 88 : 34) : (hov ? 54 : (other ? 24 : 32));
                uint8_t bg = active ? (is_left ? 64 : 74) : (hov ? 44 : (other ? 20 : 27));
                uint8_t bb = active ? (is_left ? 26 : 68) : (hov ? 26 : (other ? 17 : 21));
                FillRect32(out_base, out_w, out_h, out_pitch, tx, sel_y, tab_w, sel_h, br, bg, bb, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, tx, sel_y, tab_w, sel_h,
                                 active ? bd_t : 1,
                                 active ? (is_left ? 242 : 124) : 84,
                                 active ? (is_left ? 202 : 216) : 70,
                                 active ? (is_left ? 98  : 196) : 48, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, tx + 1, sel_y, tab_w - 2, sel_h,
                                      tfpx, pnm.c_str(), 1,
                                      active ? 255 : (other ? 116 : 204),
                                      active ? 244 : (other ? 108 : 194),
                                      active ? 192 : (other ? 96  : 172), rs, gs, bs);
                tm.hitboxes.push_back({tx, sel_y, tx + tab_w, sel_y + sel_h, (is_left ? 5100 : 5200) + i});
            }

            /* Live Carry Weight Progress Bar + Nested Container Stack */
            auto &stack = is_left ? tm.left_stack : tm.right_stack;
            PartyTradeValidateStack(stack, int16_t(npc));
            bool in_cont = !stack.empty();
            int16_t eff_owner = in_cont ? stack.back() : int16_t(npc);
            auto items = CollectDirectChildren(eff_owner, !in_cont);
            if (items.empty()) {
                sel_idx = 0;
            } else {
                if (sel_idx < 0) sel_idx = 0;
                if (sel_idx >= int(items.size())) sel_idx = int(items.size()) - 1;
            }
            int cur_w = ComputeActorWeightTenths(npc);
            int cur_st = (cur_w + 5) / 10;
            int max_st = std::max(1, int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc)))) * 2);
            int pct = (cur_st * 100) / max_st;

            int wb_y = pane_y + int(17 * sy);
            int wb_h = int(10 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, sel_x, wb_y, sel_w, wb_h, 30, 25, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, sel_x, wb_y, sel_w, wb_h, 1, 78, 66, 48, rs, gs, bs);
            int fw = ((sel_w - 2) * std::min(cur_st, max_st)) / max_st;
            if (cur_st > 0 && fw < 2) fw = 2;
            if (fw > 0 && wb_h > 2) {
                uint8_t fr = (pct >= 90) ? 186 : ((pct >= 70) ? 176 : (is_left ? 88 : 42));
                uint8_t fg = (pct >= 90) ? 52  : ((pct >= 70) ? 132 : (is_left ? 138 : 134));
                uint8_t fb = (pct >= 90) ? 46  : ((pct >= 70) ? 38  : (is_left ? 62 : 118));
                FillRect32(out_base, out_w, out_h, out_pitch, sel_x + 1, wb_y + 1, fw, wb_h - 2, fr, fg, fb, rs, gs, bs);
            }
            char wbuf[64];
            snprintf(wbuf, sizeof(wbuf), "負重 %d/%ds  ·  %s %zu/16 %s%s",
                     cur_st, max_st, in_cont ? "容器" : "背包", items.size(),
                     in_cont ? "件" : "格", dead ? "（陣亡）" : "");
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, sel_x + 2, wb_y, sel_w - 4, wb_h,
                                  tfpx, wbuf, 1, 248, 240, 214, rs, gs, bs);

            /* Breadcrumb & "回上一層" Bar when drilled into a nested container */
            int list_y = pane_y + int(29 * sy);
            int row_h = int(13 * sy);
            int kVisRows = 7;
            int rfpx = std::max(10, 5 * scale_factor);
            int bfpx = std::max(9,  4 * scale_factor + scale_factor / 2);

            if (in_cont) {
                int bc_y = pane_y + int(29 * sy);
                int bc_h = int(12 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, sel_x, bc_y, sel_w, bc_h,
                           is_left ? 44 : 26, is_left ? 35 : 44, is_left ? 22 : 42, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, sel_x, bc_y, sel_w, bc_h, 1,
                                 is_left ? 148 : 88, is_left ? 118 : 158, is_left ? 66 : 144, rs, gs, bs);

                std::string owner_nm = ReadPartyMemberNameZh(mem_idx);
                if (owner_nm.empty()) owner_nm = "隊員";
                std::string cnm = LookupObjDisplayNameZh(eff_owner);
                if (cnm.empty()) cnm = "容器";
                std::string path_str = (stack.size() == 1)
                                           ? (owner_nm + " > " + cnm)
                                           : (owner_nm + " > … > " + cnm);

                int up_w = int(42 * sx);
                int up_x = sel_x + sel_w - up_w - int(2 * sx);
                int up_y = bc_y + 1, up_h = bc_h - 2;
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      sel_x + int(4 * sx), bc_y, up_x - sel_x - int(6 * sx), bc_h,
                                      bfpx, path_str.c_str(), 0,
                                      is_left ? 255 : 182, is_left ? 232 : 248, is_left ? 162 : 234, rs, gs, bs);

                bool uhov = (g_rt.mouse_surf_x >= up_x && g_rt.mouse_surf_x < up_x + up_w &&
                             g_rt.mouse_surf_y >= up_y && g_rt.mouse_surf_y < up_y + up_h);
                FillRect32(out_base, out_w, out_h, out_pitch, up_x, up_y, up_w, up_h,
                           uhov ? 96 : 56, uhov ? 72 : 44, uhov ? 32 : 28, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, up_x, up_y, up_w, up_h, 1,
                                 uhov ? 246 : 162, uhov ? 208 : 132, uhov ? 104 : 78, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, up_x, up_y, up_w, up_h,
                                      bfpx, "← 回上一層", 1, 255, 240, 194, rs, gs, bs);
                tm.hitboxes.push_back({up_x, up_y, up_x + up_w, up_y + up_h, is_left ? 5400 : 5401});

                list_y = bc_y + bc_h + int(2 * sy);
                kVisRows = 6;
            }

            /* Scrollable Item Rows */
            int max_sc = std::max(0, int(items.size()) - kVisRows);
            if (scroll > max_sc) scroll = max_sc;
            if (scroll < 0) scroll = 0;

            if (items.empty()) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x, list_y + int(18 * sy),
                                      pane_w, int(24 * sy), rfpx,
                                      in_cont ? "（此容器目前是空的）" : "（背包目前沒有物品）", 1,
                                      148, 136, 116, rs, gs, bs);
            } else {
                int btn_w = int(34 * sx);
                int wt_w  = int(22 * sx);
                for (int r = 0; r < kVisRows; ++r) {
                    int idx = scroll + r;
                    if (idx >= int(items.size())) break;
                    int16_t item = items[size_t(idx)];
                    int ry = list_y + r * row_h;
                    uint16_t ish = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item * 2)));
                    uint16_t ityp = ish & 0x3FFu;
                    bool is_cont = IsContainerObjType(ityp);
                    bool is_locked_c = is_cont && IsContainerStrictlyLocked(item);
                    int row_act = (is_left ? 10000 : 12000) + int(item);
                    int row_x0 = pane_x + 2;
                    int bx = pane_x + pane_w - btn_w - int(3 * sx);
                    int row_info_w = std::max(16, bx - row_x0 - int(2 * sx));
                    bool rhov = is_cont && (g_rt.mouse_surf_x >= row_x0 && g_rt.mouse_surf_x < row_x0 + row_info_w &&
                                            g_rt.mouse_surf_y >= ry && g_rt.mouse_surf_y < ry + row_h);
                    bool rsel = is_cont && (tm.last_row_action == row_act);
                    bool kbd_sel = (pane_focused && idx == sel_idx);
                    if (kbd_sel) { kbd_item = item; kbd_owner = int16_t(npc); }
                    if (g_rt.mouse_surf_x >= pane_x + 2 && g_rt.mouse_surf_x < pane_x + pane_w - 2 &&
                        g_rt.mouse_surf_y >= ry && g_rt.mouse_surf_y < ry + row_h) {
                        hover_item = item;
                        hover_owner = int16_t(npc);
                    }

                    if (kbd_sel) {
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, pane_w - 4, row_h,
                                   is_left ? 66 : 28, is_left ? 50 : 60, is_left ? 24 : 54, rs, gs, bs);
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, std::max(2, scale_factor), row_h,
                                   is_left ? 244 : 124, is_left ? 204 : 224, is_left ? 96 : 202, rs, gs, bs);
                    } else if (rhov || rsel) {
                        FillRect32(out_base, out_w, out_h, out_pitch, row_x0, ry, row_info_w, row_h,
                                   is_left ? 48 : 30, is_left ? 38 : 48, is_left ? 24 : 44, rs, gs, bs);
                        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, row_x0, ry, row_info_w, row_h, 1,
                                         is_left ? 176 : 96, is_left ? 142 : 176, is_left ? 76 : 158, rs, gs, bs);
                    } else if (r & 1) {
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, pane_w - 4, row_h,
                                   is_left ? 26 : 24, is_left ? 22 : 24, is_left ? 17 : 22, rs, gs, bs);
                    }

                    std::string inm = LookupObjDisplayNameZh(item);
                    if (inm.empty()) inm = "物品";
                    if (is_cont) {
                        if (is_locked_c) {
                            inm = "[鎖] " + inm;
                        } else {
                            size_t cnt = CollectDirectChildren(item, false).size();
                            inm = "◆ " + inm + " (" + std::to_string(cnt) + ")";
                        }
                    } else if (IsStackableObjType(ityp) && g_rt.prof.ds_Amount != 0) {
                        int qty = int(mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Amount + item * 2))) & 0xFFu);
                        if (qty > 1) inm += " x" + std::to_string(qty);
                    }
                    std::string wstr = FormatWeightTenthsZh(GetSubtreeWeightTenths(item));
                    int name_w = pane_w - btn_w - wt_w - int(10 * sx);
                    uint8_t nr = is_cont ? (is_locked_c ? 186 : 255) : 238;
                    uint8_t ng = is_cont ? (is_locked_c ? 142 : 224) : 230;
                    uint8_t nb = is_cont ? (is_locked_c ? 124 : 142) : 210;
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x + int(5 * sx), ry, name_w, row_h,
                                          rfpx, inm.c_str(), 0, nr, ng, nb, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x + int(4 * sx) + name_w, ry, wt_w, row_h,
                                          bfpx, wstr.c_str(), 2, 162, 152, 132, rs, gs, bs);
                    if (is_cont) {
                        tm.hitboxes.push_back({row_x0, ry, row_x0 + row_info_w, ry + row_h, row_act});
                    }

                    int by = ry + 1, bh = row_h - 2;
                    bool bhov = !dead && (g_rt.mouse_surf_x >= bx && g_rt.mouse_surf_x < bx + btn_w &&
                                          g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
                    const char *blbl = is_left ? "移交 →" : "← 移交";
                    int bact = (is_left ? 6000 : 8000) + int(item);
                    if (tm.equip_view && is_left) {
                        if (is_cont) blbl = "展開";
                        else if (IsEquipableObjType(ityp)) blbl = "裝備";
                        else if (IsUsableObjType(ityp)) blbl = "使用";
                        else blbl = "察看";
                        bact = 16000 + int(item);
                    }
                    FillRect32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                               is_left ? (bhov ? 98 : 56) : (bhov ? 42 : 28),
                               is_left ? (bhov ? 74 : 44) : (bhov ? 88 : 56),
                               is_left ? (bhov ? 28 : 22) : (bhov ? 78 : 52), rs, gs, bs);
                    DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh, 1,
                                     is_left ? (bhov ? 244 : 152) : (bhov ? 132 : 76),
                                     is_left ? (bhov ? 204 : 122) : (bhov ? 224 : 148),
                                     is_left ? (bhov ? 98  : 66)  : (bhov ? 198 : 134), rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                                          bfpx, blbl, 1,
                                          is_left ? (bhov ? 255 : 244) : (bhov ? 232 : 178),
                                          is_left ? (bhov ? 244 : 222) : (bhov ? 255 : 238),
                                          is_left ? (bhov ? 186 : 158) : (bhov ? 242 : 220), rs, gs, bs);
                    if (!dead) {
                        tm.hitboxes.push_back({bx, by, bx + btn_w, by + bh, bact});
                    }
                }
            }

            if (max_sc > 0) {
                int fy = pane_y + pane_h - int(14 * sy);
                int fh = int(11 * sy);
                int sw = int(16 * sx);
                int ux = pane_x + pane_w - sw * 2 - int(6 * sx);
                int dx_p = pane_x + pane_w - sw - int(4 * sx);
                FillRect32(out_base, out_w, out_h, out_pitch, ux, fy, sw, fh, 42, 34, 24, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ux, fy, sw, fh, 1, 118, 94, 54, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ux, fy, sw, fh, bfpx, "▲", 1, 224, 206, 168, rs, gs, bs);
                tm.hitboxes.push_back({ux, fy, ux + sw, fy + fh, is_left ? 5300 : 5310});
                FillRect32(out_base, out_w, out_h, out_pitch, dx_p, fy, sw, fh, 42, 34, 24, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, dx_p, fy, sw, fh, 1, 118, 94, 54, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, dx_p, fy, sw, fh, bfpx, "▼", 1, 224, 206, 168, rs, gs, bs);
                tm.hitboxes.push_back({dx_p, fy, dx_p + sw, fy + fh, is_left ? 5301 : 5311});
            }
        };

        auto draw_equip_pane = [&](int pane_x) {
            int mem_idx = tm.left_member;
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx)));
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
            bool dead = (nst & 0x10u) != 0;
            bool pane_focused = tm.focus_right;

            FillRect32(out_base, out_w, out_h, out_pitch, pane_x, pane_y, pane_w, pane_h, 20, 17, 14, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, pane_x, pane_y, pane_w, pane_h,
                             pane_focused ? bd_t : 1,
                             pane_focused ? 124 : 92, pane_focused ? 216 : 122, pane_focused ? 196 : 112, rs, gs, bs);

            int sub_h = int(14 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 1, pane_y + 1, pane_w - 2, sub_h, 24, 38, 36, rs, gs, bs);
            auto eq_items = CollectEquippedItems(int16_t(npc));
            std::string pnm = ReadPartyMemberNameZh(mem_idx);
            if (pnm.empty()) pnm = "隊員";
            char ehdr[96];
            snprintf(ehdr, sizeof(ehdr), "%s 穿戴裝備（%zu 件）", pnm.c_str(), eq_items.size());
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x + int(5 * sx), pane_y, pane_w - int(10 * sx), sub_h,
                                  std::max(10, 5 * scale_factor + scale_factor / 4), ehdr, 0, 168, 236, 218, rs, gs, bs);

            if (eq_items.empty()) {
                tm.right_sel = 0;
            } else {
                if (tm.right_sel < 0) tm.right_sel = 0;
                if (tm.right_sel >= int(eq_items.size())) tm.right_sel = int(eq_items.size()) - 1;
            }
            int list_y = pane_y + sub_h + int(3 * sy);
            int row_h = int(13 * sy);
            int kVisRows = 8;
            int rfpx = std::max(10, 5 * scale_factor);
            int bfpx = std::max(9,  4 * scale_factor + scale_factor / 2);
            int max_sc = std::max(0, int(eq_items.size()) - kVisRows);
            if (tm.right_scroll > max_sc) tm.right_scroll = max_sc;
            if (tm.right_scroll < 0) tm.right_scroll = 0;

            if (eq_items.empty()) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x, list_y + int(18 * sy),
                                      pane_w, int(24 * sy), rfpx, "（目前未穿戴任何裝備）", 1,
                                      148, 136, 116, rs, gs, bs);
            } else {
                int btn_w = int(34 * sx);
                int wt_w  = int(22 * sx);
                for (int r = 0; r < kVisRows; ++r) {
                    int idx = tm.right_scroll + r;
                    if (idx >= int(eq_items.size())) break;
                    int16_t item = eq_items[size_t(idx)];
                    int ry = list_y + r * row_h;
                    bool kbd_sel = (pane_focused && idx == tm.right_sel);
                    if (kbd_sel) { kbd_item = item; kbd_owner = int16_t(npc); }
                    if (g_rt.mouse_surf_x >= pane_x + 2 && g_rt.mouse_surf_x < pane_x + pane_w - 2 &&
                        g_rt.mouse_surf_y >= ry && g_rt.mouse_surf_y < ry + row_h) {
                        hover_item = item;
                        hover_owner = int16_t(npc);
                    }
                    if (kbd_sel) {
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, pane_w - 4, row_h, 28, 60, 54, rs, gs, bs);
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, std::max(2, scale_factor), row_h, 124, 224, 202, rs, gs, bs);
                    } else if (r & 1) {
                        FillRect32(out_base, out_w, out_h, out_pitch, pane_x + 2, ry, pane_w - 4, row_h, 24, 24, 22, rs, gs, bs);
                    }
                    std::string inm = LookupObjDisplayNameZh(item);
                    if (inm.empty()) inm = "裝備";
                    std::string wstr = FormatWeightTenthsZh(GetSubtreeWeightTenths(item));
                    int name_w = pane_w - btn_w - wt_w - int(10 * sx);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x + int(5 * sx), ry, name_w, row_h,
                                          rfpx, inm.c_str(), 0, 232, 242, 230, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, pane_x + int(4 * sx) + name_w, ry, wt_w, row_h,
                                          bfpx, wstr.c_str(), 2, 152, 168, 160, rs, gs, bs);
                    int bx = pane_x + pane_w - btn_w - int(3 * sx);
                    int by = ry + 1, bh = row_h - 2;
                    bool bhov = !dead && (g_rt.mouse_surf_x >= bx && g_rt.mouse_surf_x < bx + btn_w &&
                                          g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
                    FillRect32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                               bhov ? 42 : 28, bhov ? 88 : 56, bhov ? 78 : 52, rs, gs, bs);
                    DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh, 1,
                                     bhov ? 132 : 76, bhov ? 224 : 148, bhov ? 198 : 134, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, by, btn_w, bh,
                                          bfpx, "卸下", 1, bhov ? 232 : 178, bhov ? 255 : 238, bhov ? 242 : 220, rs, gs, bs);
                    if (!dead) {
                        tm.hitboxes.push_back({bx, by, bx + btn_w, by + bh, 14000 + int(item)});
                    }
                }
            }
        };

        draw_member_pane(true, bar_x);
        if (tm.equip_view) {
            draw_equip_pane(bar_x + pane_w + pane_gap);
        } else {
            draw_member_pane(false, bar_x + pane_w + pane_gap);
        }

        /* Selected / Hovered Item Stats Inspector Strip */
        {
            int16_t ins_item = (hover_item >= 0) ? hover_item : kbd_item;
            int16_t ins_owner = (hover_item >= 0) ? hover_owner : kbd_owner;
            int info_y = pane_y + pane_h + int(2 * sy);
            int info_h = int(12 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, bar_x, info_y, bar_w, info_h, 30, 26, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bar_x, info_y, bar_w, info_h, 1, 108, 92, 58, rs, gs, bs);
            std::string stats = (ins_item >= 0)
                                    ? BuildItemStatsSummaryZh(ins_item, ins_owner)
                                    : "（選取或滑鼠指向物品可檢視傷害、防禦、彈藥與用途）";
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bar_x + int(5 * sx), info_y, bar_w - int(10 * sx), info_h,
                                  std::max(9, 4 * scale_factor + scale_factor / 2), stats.c_str(), 0,
                                  246, 228, 168, rs, gs, bs);
        }

        /* Bottom Toast / Hint Bar */
        int fy = py0 + ph - int(13 * sy), fh = int(12 * sy);
        int ffpx = std::max(10, 5 * scale_factor);
        if (!tm.toast_msg.empty()) {
            bool ok_t = (tm.toast_msg.rfind("✓", 0) == 0);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx, tm.toast_msg.c_str(), 1,
                                  ok_t ? 168 : 252, ok_t ? 242 : 146, ok_t ? 174 : 118, rs, gs, bs);
        } else {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx,
                                  g_rt.gamepad.mode_active
                                      ? (tm.equip_view
                                             ? "方向鍵選取  ·  [A] 裝備/卸下  ·  [X] 使用  ·  [LT] 察看  ·  [Y] 夥伴交換  ·  [B] 返回/關閉"
                                             : "方向鍵選取  ·  [A] 移交  ·  [X] 展開/使用  ·  [RT] 裝備  ·  [Y] 裝備欄  ·  [LB/RB] 換人  ·  [B] 返回")
                                      : (tm.equip_view
                                             ? "方向鍵選取  ·  Enter 裝備/卸下  ·  U 使用  ·  L 察看  ·  X 丟棄  ·  G 切換夥伴  ·  Esc 關閉"
                                             : "方向鍵選取  ·  Enter 移交  ·  E 展開/使用  ·  F 裝備  ·  G 裝備欄  ·  Q/R 換隊員  ·  Esc 關閉"),
                                  1, 166, 152, 130, rs, gs, bs);
        }
    }

    /* ---- 4. 2-Pane Party Overview & Character Attributes Modal (Hotkey P) ---- */
    if (g_rt.party_modal.open) {
        auto &pm = g_rt.party_modal;
        if (pm.toast_frames > 0) {
            pm.toast_frames--;
            if (pm.toast_frames == 0) pm.toast_msg.clear();
        }
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1) { pm.Close(); return; }
        if (psz > 8) psz = 8;
        if (pm.sel_member < 0 || pm.sel_member >= psz) pm.sel_member = 0;
        pm.hitboxes.clear();

        const bool is_md = (g_rt.prof.game_id == "md");
        int active_idx = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
        int solo_mem = int(int8_t(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SoloMember))));
        bool in_cbt = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0);

        FillRectAlpha32(out_base, out_w, out_h, out_pitch, 0, 0, int(out_w), int(out_h), 0, 0, 0, 128, rs, gs, bs);

        int px0 = int(12 * sx), py0 = int(10 * sy), pw = int(296 * sx), ph = int(180 * sy);
        pm.panel_x0 = px0; pm.panel_y0 = py0; pm.panel_x1 = px0 + pw; pm.panel_y1 = py0 + ph;

        FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 24, 20, 16, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, bd_t, 212, 174, 88, rs, gs, bs);

        /* Header Bar */
        int hdr_h = int(16 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + bd_t, pw - 2 * bd_t, hdr_h, 46, 35, 22, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, px0 + bd_t, py0 + hdr_h, pw - 2 * bd_t, 1, 136, 106, 56, rs, gs, bs);
        char phdr[96];
        if (solo_mem >= 0 && solo_mem < psz) {
            std::string snm = ReadPartyMemberNameZh(solo_mem);
            if (snm.empty()) snm = "隊員" + std::to_string(solo_mem + 1);
            snprintf(phdr, sizeof(phdr), "隊伍狀態與角色屬性（%d 人 · 單人：%s）", psz, snm.c_str());
        } else {
            snprintf(phdr, sizeof(phdr), "隊伍狀態與角色屬性（%d 人 · 全隊行動）", psz);
        }
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              px0 + int(8 * sx), py0, pw - int(112 * sx), hdr_h,
                              std::max(11, 5 * scale_factor + scale_factor / 2), phdr, 0,
                              255, 228, 142, rs, gs, bs);

        /* Top-right Close & Jump-to-Backpack buttons */
        int clw = int(38 * sx), clh = int(12 * sy);
        int clx = px0 + pw - clw - int(5 * sx), cly = py0 + int(2 * sy);
        int bgw = int(52 * sx), bgx = clx - bgw - int(4 * sx);
        bool bg_hov = (g_rt.mouse_surf_x >= bgx && g_rt.mouse_surf_x < bgx + bgw &&
                       g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
        FillRect32(out_base, out_w, out_h, out_pitch, bgx, cly, bgw, clh,
                   in_cbt ? 32 : (bg_hov ? 82 : 48), in_cbt ? 28 : (bg_hov ? 64 : 38), in_cbt ? 22 : (bg_hov ? 26 : 24), rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bgx, cly, bgw, clh, 1,
                         in_cbt ? 76 : (bg_hov ? 242 : 146), in_cbt ? 66 : (bg_hov ? 202 : 118), in_cbt ? 48 : (bg_hov ? 98 : 70), rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bgx, cly, bgw, clh,
                              std::max(10, 5 * scale_factor), "背包裝備 (I)", 1,
                              in_cbt ? 128 : 248, in_cbt ? 118 : 232, in_cbt ? 96 : 184, rs, gs, bs);
        pm.hitboxes.push_back({bgx, cly, bgx + bgw, cly + clh, 20203});

        bool cl_hov = (g_rt.mouse_surf_x >= clx && g_rt.mouse_surf_x < clx + clw &&
                       g_rt.mouse_surf_y >= cly && g_rt.mouse_surf_y < cly + clh);
        FillRect32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                   cl_hov ? 96 : 56, cl_hov ? 44 : 36, cl_hov ? 34 : 26, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh, 1,
                         cl_hov ? 242 : 146, cl_hov ? 172 : 118, cl_hov ? 112 : 70, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, clx, cly, clw, clh,
                              std::max(10, 5 * scale_factor), "× 關閉", 1, 248, 228, 186, rs, gs, bs);
        pm.hitboxes.push_back({clx, cly, clx + clw, cly + clh, 20000});

        /* Two Side-by-Side Panes: Left = Full Party Roster, Right = Selected Member Detailed Sheet */
        int bar_x = px0 + int(6 * sx);
        int bar_w = pw - int(12 * sx);
        int pane_y = py0 + int(19 * sy);
        int pane_h = int(146 * sy);
        int pane_gap = int(6 * sx);
        int lp_w = int(134 * sx);
        int rp_w = bar_w - lp_w - pane_gap;
        int lp_x = bar_x;
        int rp_x = bar_x + lp_w + pane_gap;
        int sub_h = int(13 * sy);
        int sfpx = std::max(10, 5 * scale_factor + scale_factor / 4);
        int rfpx = std::max(10, 5 * scale_factor);
        int bfpx = std::max(9,  4 * scale_factor + scale_factor / 2);

        /* ---- LEFT PANE: Full Party Overview ---- */
        FillRect32(out_base, out_w, out_h, out_pitch, lp_x, pane_y, lp_w, pane_h, 20, 17, 14, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, lp_x, pane_y, lp_w, pane_h, bd_t, 236, 194, 96, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 1, pane_y + 1, lp_w - 2, sub_h, 40, 32, 20, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + int(5 * sx), pane_y, lp_w - int(10 * sx), sub_h,
                              sfpx, "全隊狀態總覽（↑↓ 切換）", 0, 246, 214, 134, rs, gs, bs);

        int list_y = pane_y + sub_h + int(2 * sy);
        int avail_h = pane_h - sub_h - int(4 * sy);
        int row_h = std::min(int(22 * sy), std::max(int(15 * sy), avail_h / std::max(1, psz)));
        for (int i = 0; i < psz; ++i) {
            uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
            uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
            uint8_t max_hp = ComputeNpcMaxHp(npc);
            uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
            uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
            bool dead = (nst & 0x10u) != 0;
            bool is_wild = ((ost & 0x80u) != 0 && npc != 1);
            uint8_t cmode = ReadNpcComMode(npc);
            StatusBadgeSpec badge = GetPrimaryNpcStatusBadge(npc, nst, ost);

            int ry = list_y + i * row_h;
            bool sel = (i == pm.sel_member);
            bool hov = (g_rt.mouse_surf_x >= lp_x + 2 && g_rt.mouse_surf_x < lp_x + lp_w - 2 &&
                        g_rt.mouse_surf_y >= ry && g_rt.mouse_surf_y < ry + row_h - 1);
            if (sel) {
                FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, lp_w - 4, row_h - 1, 68, 52, 24, rs, gs, bs);
                FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, std::max(2, scale_factor), row_h - 1, 246, 208, 98, rs, gs, bs);
            } else if (hov) {
                FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, lp_w - 4, row_h - 1, 40, 33, 24, rs, gs, bs);
            } else if (i & 1) {
                FillRect32(out_base, out_w, out_h, out_pitch, lp_x + 2, ry, lp_w - 4, row_h - 1, 26, 22, 17, rs, gs, bs);
            }

            std::string pnm = ReadPartyMemberNameZh(i);
            if (pnm.empty()) pnm = "隊員" + std::to_string(i + 1);
            std::string title_s = std::to_string(i + 1) + ". " + pnm;
            if (solo_mem == i) title_s += " [單人]";
            else if (active_idx == i) title_s += " ★";

            int r1h = (row_h * 55) / 100;
            int r2y = ry + r1h;
            int r2h = std::max(6, row_h - r1h - 2);
            int eff_hp = dead ? 0 : std::min<int>(hp, max_hp);
            int pct = (max_hp > 0) ? ((eff_hp * 100) / int(max_hp)) : 0;

            char hpbuf[24];
            snprintf(hpbuf, sizeof(hpbuf), "%d/%d", int(hp), int(max_hp));
            int hpw = int(34 * sx);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + int(5 * sx), ry, lp_w - hpw - int(8 * sx), r1h,
                                  rfpx, title_s.c_str(), 0,
                                  dead ? 176 : (sel ? 255 : 236), dead ? 120 : (sel ? 242 : 226), dead ? 112 : (sel ? 186 : 204), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, lp_x + lp_w - hpw - int(4 * sx), ry, hpw, r1h,
                                  bfpx, hpbuf, 2,
                                  (dead || pct < 30) ? 248 : 226, (dead || pct < 30) ? 124 : 224, (dead || pct < 30) ? 112 : 196, rs, gs, bs);

            /* Row 2: HP Bar + Status Badge + Clickable Combat AI Mode Pill */
            int ai_w = int(36 * sx);
            int ai_x = lp_x + lp_w - ai_w - int(4 * sx);
            int badge_w = badge.label ? int(22 * sx) : 0;
            int hp_x = lp_x + int(5 * sx);
            int hp_w = std::max(18, ai_x - hp_x - (badge.label ? (badge_w + int(4 * sx)) : int(3 * sx)));
            int hp_by = r2y + std::max(0, (r2h - std::max(5, int(4 * sy))) / 2);
            int hp_bh = std::max(5, int(4 * sy));
            FillRect32(out_base, out_w, out_h, out_pitch, hp_x, hp_by, hp_w, hp_bh, 38, 30, 22, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, hp_x, hp_by, hp_w, hp_bh, 1, 20, 16, 12, rs, gs, bs);
            int fw = (max_hp > 0) ? (((hp_w - 2) * eff_hp) / int(max_hp)) : 0;
            if (eff_hp > 0 && fw < 2) fw = 2;
            if (fw > 0 && hp_bh > 2) {
                uint8_t fr = (pct >= 60) ? 56 : ((pct >= 30) ? 228 : 216);
                uint8_t fg = (pct >= 60) ? 178 : ((pct >= 30) ? 166 : 58);
                uint8_t fb = (pct >= 60) ? 74 : ((pct >= 30) ? 42 : 50);
                FillRect32(out_base, out_w, out_h, out_pitch, hp_x + 1, hp_by + 1, fw, hp_bh - 2, fr, fg, fb, rs, gs, bs);
            }
            if (badge.label) {
                int bx = hp_x + hp_w + int(2 * sx);
                FillRect32(out_base, out_w, out_h, out_pitch, bx, r2y, badge_w, r2h, badge.bg_r, badge.bg_g, badge.bg_b, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, r2y, badge_w, r2h,
                                      std::max(8, 4 * scale_factor), badge.label, 1, badge.fg_r, badge.fg_g, badge.fg_b, rs, gs, bs);
            }
            bool ai_hov = (g_rt.mouse_surf_x >= ai_x && g_rt.mouse_surf_x < ai_x + ai_w &&
                           g_rt.mouse_surf_y >= r2y && g_rt.mouse_surf_y < r2y + r2h);
            FillRect32(out_base, out_w, out_h, out_pitch, ai_x, r2y, ai_w, r2h,
                       ai_hov ? 46 : 30, ai_hov ? 82 : 52, ai_hov ? 76 : 48, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ai_x, r2y, ai_w, r2h, 1,
                             ai_hov ? 142 : 84, ai_hov ? 224 : 142, ai_hov ? 202 : 128, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ai_x, r2y, ai_w, r2h,
                                  std::max(8, 4 * scale_factor), ComModeShortLabelZh(cmode, is_wild), 1,
                                  224, 246, 236, rs, gs, bs);
            /* Push AI button BEFORE row hitbox so clicking AI cycles AI cleanly */
            pm.hitboxes.push_back({ai_x, r2y, ai_x + ai_w, r2y + r2h, 20100 + i});
            pm.hitboxes.push_back({lp_x + 2, ry, lp_x + lp_w - 2, ry + row_h - 1, 20010 + i});
        }

        /* ---- RIGHT PANE: Selected Member Detailed Character Sheet ---- */
        FillRect32(out_base, out_w, out_h, out_pitch, rp_x, pane_y, rp_w, pane_h, 20, 17, 14, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rp_x, pane_y, rp_w, pane_h, 1, 92, 122, 112, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, rp_x + 1, pane_y + 1, rp_w - 2, sub_h, 24, 38, 36, rs, gs, bs);

        int sm = pm.sel_member;
        uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + sm)));
        uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
        uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
        bool dead = (nst & 0x10u) != 0;
        bool is_wild = ((ost & 0x80u) != 0 && npc != 1);
        int str_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc))));
        int dex_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_DEXTE + npc))));
        int int_v = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_INTEL + npc))));
        bool md_talent_a = false, md_talent_psy = false, md_talent_c = false;
        if (is_md) {
            bool cursed = (ost & 0x40u) != 0;
            bool wild_b = (ost & 0x80u) != 0;
            if (npc <= 15 && g_rt.prof.ds_Talents != 0) {
                uint16_t tw = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Talents + npc * 2)));
                md_talent_a = ((tw & 0x0Fu) != 0);
                md_talent_psy = (((tw >> 4) & 0x0Fu) != 0);
                md_talent_c = (((tw >> 8) & 0x0Fu) != 0);
            }
            if (cursed) str_v -= 3;
            if (md_talent_a) str_v -= 3;
            if (wild_b) str_v += 3;
            str_v = std::max(1, std::min(30, str_v));
            if (cursed) dex_v = std::max(1, dex_v - 3);
            if (wild_b) dex_v = std::min(30, dex_v + 3);
            if (nst & 0x04u) dex_v = 1;
            if (cursed || (wild_b && npc != 1)) int_v = std::max(1, int_v - 3);
        }
        uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
        uint8_t max_hp = ComputeNpcMaxHp(npc);
        uint16_t lvl_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Level));
        uint16_t lvl_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Level + 2)));
        int lvl_v = (lvl_seg != 0) ? int(mem_readb(PhysMake(lvl_seg, uint16_t(lvl_off + npc)))) : 1;
        uint16_t exp_v = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ExpPoints + npc * 2)));
        int raw_str = int(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc))));
        int cur_st = (ComputeActorWeightTenths(npc) + 5) / 10;
        int max_st = std::max(1, raw_str * 2);
        auto bag_items = CollectDirectChildren(int16_t(npc), true);
        auto eq_items = CollectEquippedItems(int16_t(npc));
        uint8_t cmode = ReadNpcComMode(npc);
        StatusBadgeSpec badge = GetPrimaryNpcStatusBadge(npc, nst, ost);

        std::string snm = ReadPartyMemberNameZh(sm);
        if (snm.empty()) snm = "隊員" + std::to_string(sm + 1);
        char rhdr[96];
        snprintf(rhdr, sizeof(rhdr), "%s  ·  LV %d  ·  EXP %u", snm.c_str(), lvl_v, unsigned(exp_v));
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rp_x + int(6 * sx), pane_y, rp_w - int(12 * sx), sub_h,
                              sfpx, rhdr, 0, 174, 240, 222, rs, gs, bs);

        int ix = rp_x + int(6 * sx);
        int iw = rp_w - int(12 * sx);
        int cy = pane_y + sub_h + int(3 * sy);

        /* HP Bar + Status Badge */
        {
            int bh = int(10 * sy);
            int eff_hp = dead ? 0 : std::min<int>(hp, max_hp);
            int pct = (max_hp > 0) ? ((eff_hp * 100) / int(max_hp)) : 0;
            FillRect32(out_base, out_w, out_h, out_pitch, ix, cy, iw, bh, 34, 26, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ix, cy, iw, bh, 1, 88, 72, 50, rs, gs, bs);
            int fw = (max_hp > 0) ? (((iw - 2) * eff_hp) / int(max_hp)) : 0;
            if (eff_hp > 0 && fw < 2) fw = 2;
            if (fw > 0 && bh > 2) {
                uint8_t fr = (pct >= 60) ? 50 : ((pct >= 30) ? 186 : 178);
                uint8_t fg = (pct >= 60) ? 142 : ((pct >= 30) ? 132 : 48);
                uint8_t fb = (pct >= 60) ? 66 : ((pct >= 30) ? 36 : 42);
                FillRect32(out_base, out_w, out_h, out_pitch, ix + 1, cy + 1, fw, bh - 2, fr, fg, fb, rs, gs, bs);
            }
            char hline[64];
            if (badge.label) snprintf(hline, sizeof(hline), "體力 %d / %d（%s）", int(hp), int(max_hp), badge.label);
            else snprintf(hline, sizeof(hline), "體力 %d / %d（狀態良好）", int(hp), int(max_hp));
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix + 2, cy, iw - 4, bh,
                                  rfpx, hline, 1, 255, 246, 224, rs, gs, bs);
            cy += bh + int(2 * sy);
        }

        /* STR / DEX / INT Stat Bars (0..30) */
        auto draw_attr_bar = [&](const char *lbl, int val, uint8_t br, uint8_t bg, uint8_t bb) {
            int rh = int(9 * sy);
            int lw = int(26 * sx);
            int vw = int(22 * sx);
            int bw = std::max(24, iw - lw - vw - int(6 * sx));
            int bx = ix + lw + int(2 * sx);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix, cy, lw, rh, rfpx, lbl, 0, 232, 218, 186, rs, gs, bs);
            int by = cy + int(2 * sy), bh = std::max(4, rh - int(4 * sy));
            FillRect32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 32, 26, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 1, 76, 66, 50, rs, gs, bs);
            int fw = ((bw - 2) * std::max(0, std::min(30, val))) / 30;
            if (val > 0 && fw < 2) fw = 2;
            if (fw > 0 && bh > 2) FillRect32(out_base, out_w, out_h, out_pitch, bx + 1, by + 1, fw, bh - 2, br, bg, bb, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx + bw + int(2 * sx), cy, vw, rh, rfpx, std::to_string(val).c_str(), 2, 255, 242, 206, rs, gs, bs);
            cy += rh + int(1 * sy);
        };
        draw_attr_bar("力量", str_v, 198, 108, 62);
        draw_attr_bar("敏捷", dex_v, 72, 166, 118);
        draw_attr_bar("智力", int_v, 76, 134, 206);

        /* Carry Weight & Backpack Slots Bar */
        {
            cy += int(1 * sy);
            int bh = int(10 * sy);
            int pct = (cur_st * 100) / max_st;
            FillRect32(out_base, out_w, out_h, out_pitch, ix, cy, iw, bh, 30, 25, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ix, cy, iw, bh, 1, 78, 66, 48, rs, gs, bs);
            int fw = ((iw - 2) * std::min(cur_st, max_st)) / max_st;
            if (cur_st > 0 && fw < 2) fw = 2;
            if (fw > 0 && bh > 2) {
                uint8_t fr = (pct >= 90) ? 186 : ((pct >= 70) ? 176 : 74);
                uint8_t fg = (pct >= 90) ? 52  : ((pct >= 70) ? 132 : 128);
                uint8_t fb = (pct >= 90) ? 46  : ((pct >= 70) ? 38  : 112);
                FillRect32(out_base, out_w, out_h, out_pitch, ix + 1, cy + 1, fw, bh - 2, fr, fg, fb, rs, gs, bs);
            }
            char wbuf[64];
            snprintf(wbuf, sizeof(wbuf), "負重 %d/%ds  ·  背包 %zu/16 格", cur_st, max_st, bag_items.size());
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix + 2, cy, iw - 4, bh, bfpx, wbuf, 1, 248, 240, 214, rs, gs, bs);
            cy += bh + int(2 * sy);
        }

        /* Authentic Combat Stats Strip: Weapon ATK + Total Armor AC (+ MD Warmth) */
        {
            ActorCombatSummary cs = ComputeActorCombatSummary(npc);
            int sh = int(10 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, ix, cy, iw, sh, 28, 30, 26, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ix, cy, iw, sh, 1, 92, 102, 76, rs, gs, bs);
            std::string atk_s = (cs.best_dmg > 0)
                                    ? ("攻擊 " + std::to_string(cs.best_dmg) + "（" + (cs.best_weapon_name.empty() ? "武器" : cs.best_weapon_name) + "）")
                                    : "攻擊 徒手";
            std::string cbuf = atk_s + "  ·  防禦 AC " + std::to_string(cs.total_ac);
            if (is_md) cbuf += "  ·  保暖 " + std::to_string(cs.total_warmth);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix + int(3 * sx), cy, iw - int(6 * sx), sh,
                                  bfpx, cbuf.c_str(), 1, 246, 234, 178, rs, gs, bs);
            cy += sh + int(2 * sy);
        }

        /* Combat AI Tactical Card */
        {
            int ch = int(18 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, ix, cy, iw, ch, 30, 26, 20, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ix, cy, iw, ch, 1, 86, 108, 98, rs, gs, bs);
            int bt_w = int(46 * sx), bt_h = int(9 * sy);
            int bt_x = ix + iw - bt_w - int(3 * sx), bt_y = cy + int(2 * sy);
            std::string t1 = std::string("戰鬥戰術：") + ComModeShortLabelZh(cmode, is_wild);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix + int(4 * sx), cy + int(1 * sy),
                                  iw - bt_w - int(10 * sx), int(9 * sy), rfpx, t1.c_str(), 0, 255, 230, 154, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix + int(4 * sx), cy + int(9 * sy),
                                  iw - int(8 * sx), int(8 * sy), bfpx, ComModeDescZh(cmode, is_wild), 0, 190, 204, 192, rs, gs, bs);
            bool chov = (g_rt.mouse_surf_x >= bt_x && g_rt.mouse_surf_x < bt_x + bt_w &&
                         g_rt.mouse_surf_y >= bt_y && g_rt.mouse_surf_y < bt_y + bt_h);
            FillRect32(out_base, out_w, out_h, out_pitch, bt_x, bt_y, bt_w, bt_h,
                       chov ? 46 : 30, chov ? 92 : 60, chov ? 82 : 56, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bt_x, bt_y, bt_w, bt_h, 1,
                             chov ? 142 : 84, chov ? 228 : 156, chov ? 204 : 140, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bt_x, bt_y, bt_w, bt_h,
                                  bfpx, "切換戰術 (C)", 1, 232, 255, 242, rs, gs, bs);
            pm.hitboxes.push_back({bt_x, bt_y, bt_x + bt_w, bt_y + bt_h, 20201});
            cy += ch + int(2 * sy);
        }

        /* MD Talents (if present) + Multi-line Wrapped Equipped Gear Summary */
        if (is_md && (md_talent_a || md_talent_psy || md_talent_c)) {
            std::string tstr = "特殊狀態：";
            if (md_talent_psy) tstr += "[精神感應] ";
            if (md_talent_c) tstr += "[強化潛能] ";
            if (md_talent_a) tstr += "[力量受損] ";
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix, cy, iw, int(9 * sy),
                                  bfpx, tstr.c_str(), 0, 196, 174, 248, rs, gs, bs);
            cy += int(10 * sy);
        }
        {
            auto measure_str_w = [&](const std::string &s) -> int {
                std::vector<uint32_t> cps;
                if (!DecodeUtf8Strict(s, cps)) return 0;
                int w = 0;
                for (uint32_t cp : cps) w += g_rt.font.GetGlyph(bfpx, cp).advance_px;
                return w;
            };
            int eq_bottom = pane_y + pane_h - int(18 * sy);
            int line_h = int(10 * sy);
            int max_lines = std::max(1, std::min(3, (eq_bottom - cy) / std::max(1, line_h)));
            std::vector<std::string> eq_lines;
            if (eq_items.empty()) {
                eq_lines.push_back("穿戴裝備：（未穿戴）");
            } else {
                std::string cur = "穿戴裝備：";
                bool first_on_line = true;
                for (size_t k = 0; k < eq_items.size(); ++k) {
                    std::string enm = LookupObjDisplayNameZh(eq_items[k]);
                    if (enm.empty()) enm = "裝備";
                    std::string tok = first_on_line ? enm : ("、" + enm);
                    if (measure_str_w(cur + tok) <= iw) {
                        cur += tok;
                        first_on_line = false;
                    } else if (int(eq_lines.size()) + 1 < max_lines) {
                        eq_lines.push_back(cur);
                        cur = enm;
                        first_on_line = false;
                    } else {
                        /* Final line full: neatly append ellipsis count instead of clipping mid-glyph */
                        std::string more = "…等" + std::to_string(eq_items.size()) + "件";
                        while (!cur.empty() && measure_str_w(cur + more) > iw) {
                            PopBackUtf8Char(cur);
                        }
                        cur += more;
                        break;
                    }
                }
                if (!cur.empty()) eq_lines.push_back(cur);
            }
            for (size_t li = 0; li < eq_lines.size(); ++li) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix, cy + int(li) * line_h, iw, line_h,
                                      bfpx, eq_lines[li].c_str(), 0, 214, 210, 192, rs, gs, bs);
            }
        }

        /* Bottom Action Buttons inside Right Pane: Quick Heal + Solo/Party Toggle + Open Backpack */
        {
            int by = pane_y + pane_h - int(15 * sy);
            int bh = int(12 * sy);
            int gap = int(3 * sx);
            int bw = (iw - gap * 2) / 3;

            /* Button 1: Quick Heal (H) */
            int heal_cnt = CountPartyHealingSupplies();
            char hlbl[48];
            snprintf(hlbl, sizeof(hlbl), "快速治療(%d)", heal_cnt);
            bool hhov = (g_rt.mouse_surf_x >= ix && g_rt.mouse_surf_x < ix + bw &&
                         g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
            FillRect32(out_base, out_w, out_h, out_pitch, ix, by, bw, bh,
                       heal_cnt <= 0 ? 30 : (hhov ? 44 : 28),
                       heal_cnt <= 0 ? 28 : (hhov ? 98 : 66),
                       heal_cnt <= 0 ? 24 : (hhov ? 52 : 36), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, ix, by, bw, bh, 1,
                             heal_cnt <= 0 ? 74 : (hhov ? 142 : 86),
                             heal_cnt <= 0 ? 68 : (hhov ? 236 : 168),
                             heal_cnt <= 0 ? 54 : (hhov ? 148 : 98), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, ix, by, bw, bh,
                                  bfpx, hlbl, 1,
                                  heal_cnt <= 0 ? 136 : 216, heal_cnt <= 0 ? 128 : 255, heal_cnt <= 0 ? 112 : 218, rs, gs, bs);
            pm.hitboxes.push_back({ix, by, ix + bw, by + bh, 20204});

            /* Button 2: Solo/Party Toggle (S) */
            int bx1 = ix + bw + gap;
            bool is_solo_this = (solo_mem == sm);
            const char *solo_lbl = is_solo_this ? "恢復全隊 (S)" : "單人操控 (S)";
            bool shov = !in_cbt && (g_rt.mouse_surf_x >= bx1 && g_rt.mouse_surf_x < bx1 + bw &&
                                    g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
            FillRect32(out_base, out_w, out_h, out_pitch, bx1, by, bw, bh,
                       in_cbt ? 28 : (shov ? 92 : 52), in_cbt ? 24 : (shov ? 70 : 42), in_cbt ? 20 : (shov ? 28 : 22), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx1, by, bw, bh, 1,
                             in_cbt ? 68 : (shov ? 246 : 158), in_cbt ? 60 : (shov ? 208 : 126), in_cbt ? 46 : (shov ? 104 : 68), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx1, by, bw, bh,
                                  bfpx, solo_lbl, 1, in_cbt ? 124 : 252, in_cbt ? 114 : 238, in_cbt ? 96 : 186, rs, gs, bs);
            pm.hitboxes.push_back({bx1, by, bx1 + bw, by + bh, 20202});

            /* Button 3: Open Backpack / Equip (I) */
            int bx2 = bx1 + bw + gap;
            int bw2 = (ix + iw) - bx2;
            bool ihov = !in_cbt && (g_rt.mouse_surf_x >= bx2 && g_rt.mouse_surf_x < bx2 + bw2 &&
                                    g_rt.mouse_surf_y >= by && g_rt.mouse_surf_y < by + bh);
            FillRect32(out_base, out_w, out_h, out_pitch, bx2, by, bw2, bh,
                       in_cbt ? 28 : (ihov ? 42 : 28), in_cbt ? 24 : (ihov ? 88 : 56), in_cbt ? 20 : (ihov ? 78 : 52), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx2, by, bw2, bh, 1,
                             in_cbt ? 68 : (ihov ? 132 : 76), in_cbt ? 60 : (ihov ? 224 : 148), in_cbt ? 46 : (ihov ? 198 : 134), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx2, by, bw2, bh,
                                  bfpx, "背包裝備 (I)", 1, in_cbt ? 124 : 230, in_cbt ? 114 : 252, in_cbt ? 96 : 238, rs, gs, bs);
            pm.hitboxes.push_back({bx2, by, bx2 + bw2, by + bh, 20203});
        }

        /* Bottom Toast / Hint Bar */
        int fy = py0 + ph - int(15 * sy), fh = int(13 * sy);
        int ffpx = std::max(10, 5 * scale_factor);
        if (!pm.toast_msg.empty()) {
            bool ok_t = (pm.toast_msg.rfind("✓", 0) == 0);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx, pm.toast_msg.c_str(), 1,
                                  ok_t ? 168 : 252, ok_t ? 242 : 146, ok_t ? 174 : 118, rs, gs, bs);
        } else {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px0 + int(8 * sx), fy, pw - int(16 * sx), fh,
                                  ffpx,
                                  g_rt.gamepad.mode_active
                                      ? "↑↓/[LB RB] 選隊員  ·  [A] 切戰術  ·  [RT] 快速治療  ·  [X] 單人/全隊  ·  [Y] 背包  ·  [B] 關閉"
                                      : "↑↓ 選隊員  ·  C/Enter 切戰術  ·  H 快速治療  ·  S 單人/全隊  ·  I 背包裝備  ·  Esc 關閉",
                                  1, 166, 152, 130, rs, gs, bs);
        }
    }
}

bool EscMenuCanOpen() {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) return false;
    if (g_rt.esc_menu.cmd_stage != RuntimeState::EscCmdStage::Idle) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0) return false;
    if (g_rt.win[2].active && ReadCurrentClip().win_idx == 2) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) != 0) return false;
    if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) == 0) return false;
    if (mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)) != 0) return false;
    if (g_rt.prof.ds_SelectMode != 0 &&
        mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode)) != 0) return false;
    int16_t pending_cmd = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
    if (U7HasPendingCommand(pending_cmd)) return false;
    /* AllowMouseMov is ONLY 1 while waiting at top-level GameLoop() CON_getch()
     * (never during Save/Restore/Quit Y/N prompts, Rest, or cutscenes). */
    if (g_rt.prof.ds_AllowMouseMov != 0 &&
        mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_AllowMouseMov)) == 0) return false;
    return true;
}

void EscMenuShowToast(const std::string &msg, int frames = 150) {
    g_rt.esc_menu.toast_msg = msg;
    g_rt.esc_menu.toast_frames = frames;
}

int EscMenuSettingsRowCount() {
    return (g_rt.prof.game_id == "md") ? 13 : 12;
}

int EscMenuSettingsActionAt(int row) {
    if (g_rt.prof.game_id == "md") {
        static const int kMdActs[13] = {300, 301, 302, 310, 303, 304, 305, 306, 307, 308, 309, 311, 399};
        return (row >= 0 && row < 13) ? kMdActs[row] : 399;
    } else {
        static const int kSeActs[12] = {300, 302, 310, 303, 304, 305, 306, 307, 308, 309, 311, 399};
        return (row >= 0 && row < 12) ? kSeActs[row] : 399;
    }
}

void EscMenuCloseToGame() {
    g_rt.esc_menu.page = RuntimeState::EscMenuPage::None;
    g_rt.esc_menu.toast_frames = 0;
    g_rt.esc_menu.toast_msg.clear();
    g_rt.esc_menu.hitboxes.clear();
}

void EscMenuGoBack() {
    auto &em = g_rt.esc_menu;
    if (em.page == RuntimeState::EscMenuPage::Main) {
        EscMenuCloseToGame();
    } else if (em.page == RuntimeState::EscMenuPage::ConfirmSave) {
        em.page = RuntimeState::EscMenuPage::SaveSlots;
        em.toast_frames = 0;
        em.toast_msg.clear();
    } else if (em.page == RuntimeState::EscMenuPage::ConfirmLoad) {
        em.page = RuntimeState::EscMenuPage::LoadSlots;
        em.toast_frames = 0;
        em.toast_msg.clear();
    } else if (em.page != RuntimeState::EscMenuPage::None) {
        em.page = RuntimeState::EscMenuPage::Main;
        em.toast_frames = 0;
        em.toast_msg.clear();
    }
}

void EscMenuActivateAction(int action_id) {
    auto &em = g_rt.esc_menu;
    bool in_combat = (g_rt.dgroup_seg != 0 &&
                      mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat)) != 0);

    /* Journal NPC row click (700..799) */
    if (action_id >= 700 && action_id < 800) {
        int idx = action_id - 700;
        if (idx >= 0 && idx < int(g_rt.journal_npcs.size())) {
            em.journal_npc_sel = idx;
            em.journal_line_scroll = 0;
        }
        return;
    }

    /* Multi-Slot Save click (400..406) */
    if (action_id >= 400 && action_id <= 406) {
        int sid = action_id - 400;
        if (in_combat) {
            EscMenuShowToast("戰鬥中無法儲存進度（請先按 B 結束戰鬥）");
            return;
        }
        bool occupied = (sid >= 0 && sid < int(g_rt.cached_slots.size()) && g_rt.cached_slots[size_t(sid)].exists);
        if (occupied) {
            em.confirm_slot_id = sid;
            em.page = RuntimeState::EscMenuPage::ConfirmSave;
            em.sel_idx = 0;
            em.toast_frames = 0;
            em.toast_msg.clear();
        } else {
            /* Empty slot: save immediately without extra confirmation */
            EscMenuCloseToGame();
            em.pending_save_slot = sid;
            em.cmd_stage = RuntimeState::EscCmdStage::SendSaveKey;
            em.cmd_quit_after_save = false;
            em.cmd_wait_frames = 1;
            em.cmd_timeout_frames = 30;
        }
        return;
    }

    /* Multi-Slot Load click (500..508) */
    if (action_id >= 500 && action_id <= 508) {
        int sid = action_id - 500;
        bool occupied = (sid >= 0 && sid < int(g_rt.cached_slots.size()) && g_rt.cached_slots[size_t(sid)].exists);
        if (!occupied) {
            EscMenuShowToast("此槽位尚無存檔資料");
            return;
        }
        em.confirm_slot_id = sid;
        em.page = RuntimeState::EscMenuPage::ConfirmLoad;
        em.sel_idx = 1; /* Default on Cancel for safety */
        em.toast_frames = 0;
        em.toast_msg.clear();
        return;
    }

    switch (action_id) {
        /* Main Menu (8 items) */
        case 0: /* Resume */
            EscMenuCloseToGame();
            break;
        case 1: /* Multi-Slot Save Manager */
            if (in_combat) {
                EscMenuShowToast("戰鬥中無法儲存進度（請先按 B 結束戰鬥）");
            } else {
                RefreshSaveSlotMetadata();
                em.page = RuntimeState::EscMenuPage::SaveSlots;
                em.slot_sel = 1;
                em.toast_frames = 0;
                em.toast_msg.clear();
            }
            break;
        case 2: /* Multi-Slot Load Manager */
            RefreshSaveSlotMetadata();
            em.page = RuntimeState::EscMenuPage::LoadSlots;
            em.slot_sel = 0;
            em.toast_frames = 0;
            em.toast_msg.clear();
            break;
        case 3: /* Automap */
            OpenAutomapOverlay();
            break;
        case 4: /* Adventure Journal */
            SaveJournal();
            em.page = RuntimeState::EscMenuPage::Journal;
            em.journal_line_scroll = 0;
            em.toast_frames = 0;
            em.toast_msg.clear();
            break;
        case 5: /* Controls Guide */
            em.page = RuntimeState::EscMenuPage::Controls;
            em.toast_frames = 0;
            break;
        case 6: /* Quick Settings */
            em.page = RuntimeState::EscMenuPage::Settings;
            em.sel_idx = 0;
            em.toast_frames = 0;
            break;
        case 7: /* Quit Game */
            em.page = RuntimeState::EscMenuPage::ConfirmQuit;
            em.sel_idx = 2; /* Default on Cancel */
            em.toast_frames = 0;
            break;
        case 8: /* Party Trade / Exchange Modal */
            if (in_combat) {
                EscMenuShowToast("戰鬥中無法交換物品（請先按 B 結束戰鬥）");
            } else {
                int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
                if (psz < 2) {
                    EscMenuShowToast("隊伍目前只有 1 人，尚無夥伴可交換物品");
                } else {
                    EscMenuCloseToGame();
                    OpenPartyTradeModal();
                }
            }
            break;

        /* Confirm Save */
        case 100:
            if (in_combat) {
                EscMenuShowToast("戰鬥中無法儲存進度！");
            } else {
                int sid = (em.confirm_slot_id >= 0) ? em.confirm_slot_id : 0;
                EscMenuCloseToGame();
                em.pending_save_slot = sid;
                em.cmd_stage = RuntimeState::EscCmdStage::SendSaveKey;
                em.cmd_quit_after_save = false;
                em.cmd_wait_frames = 1;
                em.cmd_timeout_frames = 30;
            }
            break;
        case 101:
            em.page = RuntimeState::EscMenuPage::SaveSlots;
            break;

        /* Confirm Load */
        case 110: {
            int sid = (em.confirm_slot_id >= 0) ? em.confirm_slot_id : 0;
            if (!RestoreSaveFromSlot(sid)) {
                EscMenuShowToast("還原存檔槽檔案失敗，請確認寫入權限");
                break;
            }
            g_rt.hud_toast_msg = "✓ 已讀取" + SlotDisplayTitle(sid);
            g_rt.hud_toast_frames = 160;
            g_rt.combat_hud.Reset(U7NowMs() + 1200);
            EscMenuCloseToGame();
            em.cmd_stage = RuntimeState::EscCmdStage::SendLoadKey;
            em.cmd_quit_after_save = false;
            em.cmd_wait_frames = 1;
            em.cmd_timeout_frames = 30;
            break;
        }
        case 111:
            em.page = RuntimeState::EscMenuPage::LoadSlots;
            break;

        /* Confirm Quit */
        case 120: /* Save & Quit (also rotates auto_1 backup) */
            if (in_combat) {
                EscMenuShowToast("戰鬥中無法存檔，請改選「直接離開」或先結束戰鬥");
            } else {
                EscMenuCloseToGame();
                em.pending_save_slot = 0;
                em.cmd_stage = RuntimeState::EscCmdStage::SendSaveKey;
                em.cmd_quit_after_save = true;
                em.cmd_wait_frames = 1;
                em.cmd_timeout_frames = 30;
            }
            break;
        case 121: /* Quit directly */
            SaveJournal();
            SaveAutomapFow();
            EscMenuCloseToGame();
            em.cmd_stage = RuntimeState::EscCmdStage::SendQuitKey;
            em.cmd_quit_after_save = false;
            em.cmd_wait_frames = 1;
            em.cmd_timeout_frames = 30;
            break;
        case 122:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 7;
            break;

        /* Controls Guide Tabs & Back */
        case 200: case 201: case 202: case 203: case 204:
            em.controls_tab = action_id - 200;
            break;
        case 299:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 5;
            break;

        /* Live Quick Settings */
        case 300: /* Sound toggle (SE: Sound+Music, MD: Sound) via native Ctrl+Z */
            BIOS_AddKeyToBuffer(0x2C1A);
            break;
        case 301: /* Music toggle (MD only) via native Ctrl+A */
            if (g_rt.prof.game_id == "md") {
                BIOS_AddKeyToBuffer(0x1E01);
            }
            break;
        case 302: /* U7 vs Classic Mouse Mode */
            g_rt.u7_mouse_enabled = !g_rt.u7_mouse_enabled;
            g_rt.u7.Reset();
            break;
        case 303: /* U7 Left-Drag */
            g_rt.u7_drag_enabled = !g_rt.u7_drag_enabled;
            break;
        case 304: /* U7 AutoWalk */
            g_rt.u7_autowalk_enabled = !g_rt.u7_autowalk_enabled;
            break;
        case 305: /* U7 Double-Click */
            g_rt.u7_dblclick_enabled = !g_rt.u7_dblclick_enabled;
            break;
        case 306: /* High-Res HUD Chinese Labels */
            g_rt.hud_labels_enabled = !g_rt.hud_labels_enabled;
            break;
        case 307: /* Dialogue Topic Clue Bar Mode: Discovered -> AllNpc -> Off */
            if (g_rt.topic_bar_mode == RuntimeState::TopicBarMode::Discovered) {
                g_rt.topic_bar_mode = RuntimeState::TopicBarMode::AllNpc;
            } else if (g_rt.topic_bar_mode == RuntimeState::TopicBarMode::AllNpc) {
                g_rt.topic_bar_mode = RuntimeState::TopicBarMode::Off;
            } else {
                g_rt.topic_bar_mode = RuntimeState::TopicBarMode::Discovered;
            }
            g_rt.topic_bar_page = 0;
            break;
        case 308: /* Hover Tooltip toggle */
            g_rt.hover_tooltip_enabled = !g_rt.hover_tooltip_enabled;
            g_rt.hover_tip.Reset();
            break;
        case 309: /* Party HP Bar & Status HUD toggle */
            g_rt.party_hud_enabled = !g_rt.party_hud_enabled;
            break;
        case 310: /* Left-Click Floating Context Menu toggle */
            g_rt.context_menu_enabled = !g_rt.context_menu_enabled;
            g_rt.ctx_menu.Close();
            break;
        case 311: /* Enemy Floating HP Bars & Damage/Heal Popups toggle */
            g_rt.combat_hud_enabled = !g_rt.combat_hud_enabled;
            g_rt.combat_hud.Reset(U7NowMs() + 300);
            break;
        case 399:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 6;
            break;

        /* Save/Load Manager Back */
        case 499:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 1;
            break;
        case 599:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 2;
            break;

        /* Adventure Journal Tabs, Scroll & Back */
        case 600: case 601: case 602:
            em.journal_tab = action_id - 600;
            break;
        case 610:
            if (em.journal_npc_scroll > 0) em.journal_npc_scroll--;
            break;
        case 611:
            if (em.journal_npc_scroll + 8 < int(g_rt.journal_npcs.size())) em.journal_npc_scroll++;
            break;
        case 620:
            if (em.journal_tab == 0 && em.journal_line_scroll > 0) em.journal_line_scroll = std::max(0, em.journal_line_scroll - 3);
            else if (em.journal_tab == 1 && em.journal_topic_scroll > 0) em.journal_topic_scroll--;
            break;
        case 621:
            if (em.journal_tab == 0) em.journal_line_scroll += 3;
            else if (em.journal_tab == 1) em.journal_topic_scroll++;
            break;
        case 699:
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 4;
            break;

        /* Automap Level Tabs, Zoom, Center, Fog Toggle & Back */
        case 800: case 801: case 802: case 803: case 804: case 805: {
            int nz = action_id - 800;
            em.map_view_z = nz;
            em.map_dragging = false;
            int cur_z = (g_rt.dgroup_seg != 0) ? int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)))) : 0;
            if (nz == cur_z && g_rt.dgroup_seg != 0) {
                int mask = (nz == 0) ? 0x3FF : 0xFF;
                em.map_center_x = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)))) & mask;
                em.map_center_y = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)))) & mask;
            } else {
                em.map_center_x = (nz == 0) ? 512 : 128;
                em.map_center_y = (nz == 0) ? 512 : 128;
            }
            break;
        }
        case 810: em.map_zoom = 1; break;
        case 811: em.map_zoom = 2; break;
        case 812: em.map_zoom = 4; break;
        case 820: { /* Center on party */
            int cur_z = (g_rt.dgroup_seg != 0) ? int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)))) : 0;
            if (cur_z < 0 || cur_z >= AutomapWorld::kNumLevels) cur_z = 0;
            int mask = (cur_z == 0) ? 0x3FF : 0xFF;
            em.map_view_z = cur_z;
            em.map_center_x = (g_rt.dgroup_seg != 0) ? (int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)))) & mask) : 0;
            em.map_center_y = (g_rt.dgroup_seg != 0) ? (int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)))) & mask) : 0;
            em.map_dragging = false;
            break;
        }
        case 821: /* Toggle Fog-of-War vs Full World Preview */
            em.map_reveal_all = !em.map_reveal_all;
            break;
        case 899:
            em.map_dragging = false;
            em.page = RuntimeState::EscMenuPage::Main;
            em.sel_idx = 3;
            break;
        default:
            break;
    }
}

void EscMenuTickCommand() {
    auto &em = g_rt.esc_menu;
    if (em.cmd_stage == RuntimeState::EscCmdStage::Idle) return;
    if (!g_wou_zh_hooks_active || g_rt.is_launcher || g_rt.dgroup_seg == 0) {
        em.cmd_stage = RuntimeState::EscCmdStage::Idle;
        em.cmd_quit_after_save = false;
        em.pending_save_slot = -1;
        return;
    }
    if (em.cmd_wait_frames > 0) {
        em.cmd_wait_frames--;
        return;
    }
    if (em.cmd_timeout_frames > 0) {
        em.cmd_timeout_frames--;
        if (em.cmd_timeout_frames == 0) {
            em.cmd_stage = RuntimeState::EscCmdStage::Idle;
            em.cmd_quit_after_save = false;
            em.pending_save_slot = -1;
            return;
        }
    }
    int16_t allow_mov = (g_rt.prof.ds_AllowMouseMov != 0)
                            ? int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_AllowMouseMov)))
                            : 0;

    switch (em.cmd_stage) {
        case RuntimeState::EscCmdStage::SendSaveKey:
            BIOS_AddKeyToBuffer(0x1F13); /* Ctrl+S */
            em.cmd_stage = RuntimeState::EscCmdStage::WaitSavePrompt;
            em.cmd_wait_frames = 2;
            em.cmd_timeout_frames = 24;
            break;
        case RuntimeState::EscCmdStage::WaitSavePrompt:
            if (allow_mov == 0) {
                BIOS_AddKeyToBuffer(0x1559); /* 'Y' */
                if (em.cmd_quit_after_save || em.pending_save_slot >= 0) {
                    em.cmd_stage = RuntimeState::EscCmdStage::WaitSaveDone;
                    em.cmd_wait_frames = 6;
                    em.cmd_timeout_frames = 220;
                } else {
                    em.cmd_stage = RuntimeState::EscCmdStage::Idle;
                }
            } else {
                /* Game declined Save (e.g. InCombat / IN_VEHICLE / Armageddon) and returned to idle */
                em.cmd_stage = RuntimeState::EscCmdStage::Idle;
                em.cmd_quit_after_save = false;
                em.pending_save_slot = -1;
                g_rt.hud_toast_msg = "目前狀態無法存檔（請確認非戰鬥／載具中）";
                g_rt.hud_toast_frames = 150;
            }
            break;
        case RuntimeState::EscCmdStage::WaitSaveDone:
            if (allow_mov != 0) {
                int target_sid = em.pending_save_slot;
                em.pending_save_slot = -1;
                if (target_sid >= 0) {
                    bool ok = MirrorSaveToSlot(target_sid, true);
                    g_rt.hud_toast_msg = ok ? ("✓ 已儲存至" + SlotDisplayTitle(target_sid) + "（並更新自動備份）")
                                            : "✓ 已儲存原版存檔（側載槽備份未設定）";
                    g_rt.hud_toast_frames = 160;
                }
                if (em.cmd_quit_after_save) {
                    em.cmd_quit_after_save = false;
                    em.cmd_stage = RuntimeState::EscCmdStage::SendQuitKey;
                    em.cmd_wait_frames = 2;
                    em.cmd_timeout_frames = 24;
                } else {
                    em.cmd_stage = RuntimeState::EscCmdStage::Idle;
                }
            }
            break;
        case RuntimeState::EscCmdStage::SendLoadKey:
            BIOS_AddKeyToBuffer(0x1312); /* Ctrl+R */
            em.cmd_stage = RuntimeState::EscCmdStage::WaitLoadPrompt;
            em.cmd_wait_frames = 2;
            em.cmd_timeout_frames = 24;
            break;
        case RuntimeState::EscCmdStage::WaitLoadPrompt:
            if (allow_mov == 0) {
                BIOS_AddKeyToBuffer(0x1559); /* 'Y' */
            }
            em.cmd_stage = RuntimeState::EscCmdStage::Idle;
            break;
        case RuntimeState::EscCmdStage::SendQuitKey:
            BIOS_AddKeyToBuffer(0x1011); /* Ctrl+Q */
            em.cmd_stage = RuntimeState::EscCmdStage::WaitQuitPrompt;
            em.cmd_wait_frames = 2;
            em.cmd_timeout_frames = 24;
            break;
        case RuntimeState::EscCmdStage::WaitQuitPrompt:
            if (allow_mov == 0) {
                BIOS_AddKeyToBuffer(0x1559); /* 'Y' */
            }
            em.cmd_stage = RuntimeState::EscCmdStage::Idle;
            break;
        default:
            em.cmd_stage = RuntimeState::EscCmdStage::Idle;
            break;
    }
}

void EscMenuOnKeyDown(int sdl_sym) {
    auto &em = g_rt.esc_menu;
    bool is_esc = (sdl_sym == 27);
    bool is_enter = (sdl_sym == 13 || sdl_sym == 271 || sdl_sym == 0x40000058 || sdl_sym == 32);
    bool is_up = (sdl_sym == 273 || sdl_sym == 0x40000052 || sdl_sym == 'w' || sdl_sym == 'W');
    bool is_down = (sdl_sym == 274 || sdl_sym == 0x40000051 || sdl_sym == 's' || sdl_sym == 'S');
    bool is_left = (sdl_sym == 276 || sdl_sym == 0x40000050 || sdl_sym == 'a' || sdl_sym == 'A');
    bool is_right = (sdl_sym == 275 || sdl_sym == 0x4000004F || sdl_sym == 'd' || sdl_sym == 'D');
    bool is_pgup = (sdl_sym == 280 || sdl_sym == 0x4000004B);
    bool is_pgdn = (sdl_sym == 281 || sdl_sym == 0x4000004E);

    if (is_esc) {
        EscMenuGoBack();
        return;
    }

    switch (em.page) {
        case RuntimeState::EscMenuPage::Main: {
            static const int kMainAct[9] = {0, 1, 2, 3, 4, 8, 5, 6, 7};
            if (is_up) {
                em.sel_idx = (em.sel_idx + 8) % 9;
            } else if (is_down) {
                em.sel_idx = (em.sel_idx + 1) % 9;
            } else if (sdl_sym >= '1' && sdl_sym <= '9') {
                em.sel_idx = sdl_sym - '1';
                EscMenuActivateAction(kMainAct[em.sel_idx]);
            } else if (sdl_sym == 9 /* SDLK_TAB */) {
                EscMenuActivateAction(3);
            } else if (sdl_sym == 'j' || sdl_sym == 'J') {
                EscMenuActivateAction(4);
            } else if (sdl_sym == 'i' || sdl_sym == 'I') {
                EscMenuActivateAction(8);
            } else if (is_enter && em.sel_idx >= 0 && em.sel_idx < 9) {
                EscMenuActivateAction(kMainAct[em.sel_idx]);
            }
            break;
        }
        case RuntimeState::EscMenuPage::Automap: {
            if (sdl_sym == 9 /* SDLK_TAB */) {
                em.map_dragging = false;
                EscMenuCloseToGame();
                return;
            }
            int mask = (em.map_view_z == 0) ? 0x3FF : 0xFF;
            int step = std::max(8, 32 / std::max(1, em.map_zoom));
            if (is_up) {
                em.map_center_y = (em.map_center_y - step) & mask;
            } else if (is_down) {
                em.map_center_y = (em.map_center_y + step) & mask;
            } else if (is_left) {
                em.map_center_x = (em.map_center_x - step) & mask;
            } else if (is_right) {
                em.map_center_x = (em.map_center_x + step) & mask;
            } else if (sdl_sym == '=' || sdl_sym == '+' || sdl_sym == 270 /* KP_PLUS */) {
                em.map_zoom = (em.map_zoom == 1) ? 2 : 4;
            } else if (sdl_sym == '-' || sdl_sym == '_' || sdl_sym == 269 /* KP_MINUS */) {
                em.map_zoom = (em.map_zoom == 4) ? 2 : 1;
            } else if (sdl_sym >= '0' && sdl_sym <= '5') {
                EscMenuActivateAction(800 + (sdl_sym - '0'));
            } else if (sdl_sym == '[' || is_pgup) {
                EscMenuActivateAction(800 + ((em.map_view_z + 5) % 6));
            } else if (sdl_sym == ']' || is_pgdn) {
                EscMenuActivateAction(800 + ((em.map_view_z + 1) % 6));
            } else if (sdl_sym == 32 || sdl_sym == 278 || sdl_sym == 0x4000004A || sdl_sym == 'c' || sdl_sym == 'C') {
                EscMenuActivateAction(820);
            } else if (sdl_sym == 'f' || sdl_sym == 'F') {
                EscMenuActivateAction(821);
            } else if (sdl_sym == 8 /* Backspace */) {
                EscMenuGoBack();
            }
            break;
        }
        case RuntimeState::EscMenuPage::SaveSlots: {
            /* Slots 1..6 (grid 0..5) + slot 0 (native quick save, index 6) */
            if (is_up) {
                em.slot_sel = (em.slot_sel > 2) ? (em.slot_sel - 2) : (em.slot_sel == 0 ? 5 : 0);
            } else if (is_down) {
                em.slot_sel = (em.slot_sel == 0) ? 1 : ((em.slot_sel + 2 <= 6) ? (em.slot_sel + 2) : 0);
            } else if (is_left || is_right) {
                if (em.slot_sel >= 1 && em.slot_sel <= 6) {
                    em.slot_sel = (em.slot_sel % 2 == 1) ? (em.slot_sel + 1) : (em.slot_sel - 1);
                }
            } else if (sdl_sym >= '1' && sdl_sym <= '6') {
                em.slot_sel = sdl_sym - '0';
                EscMenuActivateAction(400 + em.slot_sel);
            } else if (is_enter) {
                EscMenuActivateAction(400 + em.slot_sel);
            } else if (sdl_sym == 8) {
                EscMenuGoBack();
            }
            break;
        }
        case RuntimeState::EscMenuPage::LoadSlots: {
            /* Slots 0..8 (0=live, 1..6=manual, 7..8=auto) */
            if (is_up) {
                em.slot_sel = (em.slot_sel + 8) % 9;
            } else if (is_down) {
                em.slot_sel = (em.slot_sel + 1) % 9;
            } else if (is_left) {
                if (em.slot_sel >= 1 && em.slot_sel <= 8 && em.slot_sel % 2 == 0) em.slot_sel--;
            } else if (is_right) {
                if (em.slot_sel >= 1 && em.slot_sel <= 7 && em.slot_sel % 2 == 1) em.slot_sel++;
            } else if (sdl_sym >= '1' && sdl_sym <= '8') {
                em.slot_sel = sdl_sym - '0';
                EscMenuActivateAction(500 + em.slot_sel);
            } else if (sdl_sym == '0') {
                em.slot_sel = 0;
                EscMenuActivateAction(500);
            } else if (is_enter) {
                EscMenuActivateAction(500 + em.slot_sel);
            } else if (sdl_sym == 8) {
                EscMenuGoBack();
            }
            break;
        }
        case RuntimeState::EscMenuPage::Journal: {
            if (sdl_sym == 'j' || sdl_sym == 'J') {
                EscMenuCloseToGame();
                return;
            }
            if (sdl_sym >= '1' && sdl_sym <= '3') {
                em.journal_tab = sdl_sym - '1';
            } else if (is_left) {
                em.journal_tab = (em.journal_tab + 2) % 3;
            } else if (is_right) {
                em.journal_tab = (em.journal_tab + 1) % 3;
            } else if (em.journal_tab == 0) {
                int n = int(g_rt.journal_npcs.size());
                if (is_up && n > 0) {
                    em.journal_npc_sel = (em.journal_npc_sel + n - 1) % n;
                    em.journal_line_scroll = 0;
                    if (em.journal_npc_sel < em.journal_npc_scroll) em.journal_npc_scroll = em.journal_npc_sel;
                    if (em.journal_npc_sel >= em.journal_npc_scroll + 8) em.journal_npc_scroll = em.journal_npc_sel - 7;
                } else if (is_down && n > 0) {
                    em.journal_npc_sel = (em.journal_npc_sel + 1) % n;
                    em.journal_line_scroll = 0;
                    if (em.journal_npc_sel < em.journal_npc_scroll) em.journal_npc_scroll = em.journal_npc_sel;
                    if (em.journal_npc_sel >= em.journal_npc_scroll + 8) em.journal_npc_scroll = em.journal_npc_sel - 7;
                } else if (is_pgup) {
                    em.journal_line_scroll = std::max(0, em.journal_line_scroll - 4);
                } else if (is_pgdn) {
                    em.journal_line_scroll += 4;
                }
            } else if (em.journal_tab == 1) {
                if (is_up || is_pgup) em.journal_topic_scroll = std::max(0, em.journal_topic_scroll - 1);
                else if (is_down || is_pgdn) em.journal_topic_scroll++;
            }
            if (sdl_sym == 8) EscMenuGoBack();
            break;
        }
        case RuntimeState::EscMenuPage::Controls: {
            if (is_left || is_pgup) {
                em.controls_tab = (em.controls_tab + 4) % 5;
            } else if (is_right || is_pgdn) {
                em.controls_tab = (em.controls_tab + 1) % 5;
            } else if (sdl_sym >= '1' && sdl_sym <= '5') {
                em.controls_tab = sdl_sym - '1';
            } else if (sdl_sym == 8 /* Backspace */) {
                EscMenuGoBack();
            }
            break;
        }
        case RuntimeState::EscMenuPage::Settings: {
            int n = EscMenuSettingsRowCount();
            if (is_up) {
                em.sel_idx = (em.sel_idx + n - 1) % n;
            } else if (is_down) {
                em.sel_idx = (em.sel_idx + 1) % n;
            } else if (is_enter || is_left || is_right) {
                int act = EscMenuSettingsActionAt(em.sel_idx);
                if (act != 399 || is_enter) {
                    EscMenuActivateAction(act);
                }
            } else if (sdl_sym == 8 /* Backspace */) {
                EscMenuGoBack();
            }
            break;
        }
        case RuntimeState::EscMenuPage::ConfirmSave: {
            if (is_left || is_right || is_up || is_down) {
                em.sel_idx = (em.sel_idx + 1) % 2;
            } else if (is_enter) {
                EscMenuActivateAction(em.sel_idx == 0 ? 100 : 101);
            }
            break;
        }
        case RuntimeState::EscMenuPage::ConfirmLoad: {
            if (is_left || is_right || is_up || is_down) {
                em.sel_idx = (em.sel_idx + 1) % 2;
            } else if (is_enter) {
                EscMenuActivateAction(em.sel_idx == 0 ? 110 : 111);
            }
            break;
        }
        case RuntimeState::EscMenuPage::ConfirmQuit: {
            if (is_left || is_up) {
                em.sel_idx = (em.sel_idx + 2) % 3;
            } else if (is_right || is_down) {
                em.sel_idx = (em.sel_idx + 1) % 3;
            } else if (is_enter) {
                EscMenuActivateAction(120 + em.sel_idx);
            }
            break;
        }
        default:
            break;
    }
}

void WOU_ZH_TickAndDrawEscMenu32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    EscMenuTickCommand();

    auto &em = g_rt.esc_menu;
    if (!em.IsOpen()) return;
    if (em.toast_frames > 0) {
        em.toast_frames--;
        if (em.toast_frames == 0) em.toast_msg.clear();
    }

    em.hitboxes.clear();

    /* Soft dark scrim across the whole game screen */
    FillRectAlpha32(out_base, out_w, out_h, out_pitch,
                    0, 0, int(out_w), int(out_h),
                    8, 6, 4, 168, rs, gs, bs);

    const bool is_md = (g_rt.prof.game_id == "md");
    const char *game_title = is_md ? "《火星之旅》" : "《洪荒帝國》";
    const int bd_t = std::max(1, scale_factor / 2);

    auto draw_card = [&](int vx0, int vy0, int vw, int vh, const std::string &title, int back_action_id) {
        int x0 = int(vx0 * sx), y0 = int(vy0 * sy);
        int w = int(vw * sx), h = int(vh * sy);
        /* Drop shadow */
        FillRectAlpha32(out_base, out_w, out_h, out_pitch,
                        x0 + 3 * scale_factor, y0 + 3 * scale_factor, w, h,
                        0, 0, 0, 140, rs, gs, bs);
        /* Dark bronze-espresso body */
        FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, 24, 19, 14, rs, gs, bs);
        /* Header strip */
        int hdr_h = int(16 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, w, hdr_h, 38, 30, 20, rs, gs, bs);
        FillRect32(out_base, out_w, out_h, out_pitch, x0 + bd_t, y0 + hdr_h, w - 2 * bd_t, bd_t,
                   156, 120, 58, rs, gs, bs);
        /* Outer gold border & subtle inner trim */
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, bd_t, 202, 158, 76, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch,
                         x0 + bd_t * 2, y0 + bd_t * 2, w - bd_t * 4, h - bd_t * 4,
                         1, 78, 60, 34, rs, gs, bs);

        int title_font = std::max(13, 7 * scale_factor);
        if (back_action_id >= 0) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  x0 + int(6 * sx), y0 + bd_t, w - int(74 * sx), hdr_h - bd_t,
                                  title_font, title.c_str(), 0, 246, 214, 124, rs, gs, bs);
            /* Top-right clickable Back pill */
            int bx0 = x0 + w - int(64 * sx);
            int by0 = y0 + int(2.5 * sy);
            int bw = int(59 * sx);
            int bh = int(11.5 * sy);
            bool bhov = (g_rt.mouse_surf_x >= bx0 && g_rt.mouse_surf_x < bx0 + bw &&
                         g_rt.mouse_surf_y >= by0 && g_rt.mouse_surf_y < by0 + bh);
            FillRect32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh,
                       bhov ? 92 : 52, bhov ? 68 : 40, bhov ? 30 : 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx0, by0, bw, bh, 1,
                             bhov ? 242 : 148, bhov ? 204 : 114, bhov ? 104 : 60, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  bx0, by0, bw, bh,
                                  std::max(10, 5 * scale_factor + scale_factor / 2),
                                  "← 返回 (Esc)", 1,
                                  bhov ? 255 : 230, bhov ? 244 : 210, bhov ? 190 : 168,
                                  rs, gs, bs);
            em.hitboxes.push_back({bx0, by0, bx0 + bw, by0 + bh, back_action_id});
        } else {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  x0 + bd_t, y0 + bd_t, w - 2 * bd_t, hdr_h - bd_t,
                                  title_font, title.c_str(), 1, 246, 214, 124, rs, gs, bs);
        }
    };

    auto draw_action_btn = [&](int vx0, int vy0, int vw, int vh,
                               const char *left_lbl, const char *right_hint,
                               bool selected, bool danger, int action_id, bool centered = false) {
        int x0 = int(vx0 * sx), y0 = int(vy0 * sy);
        int w = int(vw * sx), h = int(vh * sy);
        bool hov = (g_rt.mouse_surf_x >= x0 && g_rt.mouse_surf_x < x0 + w &&
                    g_rt.mouse_surf_y >= y0 && g_rt.mouse_surf_y < y0 + h);
        bool hi = selected || hov;

        uint8_t br = hi ? (danger ? 108 : 84) : 38;
        uint8_t bg = hi ? (danger ? 38 : 62) : 30;
        uint8_t bb = hi ? (danger ? 30 : 26) : 22;
        uint8_t or_c = hi ? (danger ? 242 : 238) : 96;
        uint8_t og_c = hi ? (danger ? 128 : 196) : 76;
        uint8_t ob_c = hi ? (danger ? 102 : 96) : 46;

        FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, br, bg, bb, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, hi ? bd_t : 1, or_c, og_c, ob_c, rs, gs, bs);
        if (hi && !centered) {
            FillRect32(out_base, out_w, out_h, out_pitch,
                       x0 + bd_t, y0 + bd_t, std::max(2, scale_factor), h - 2 * bd_t,
                       or_c, og_c, ob_c, rs, gs, bs);
        }

        int fpx = std::max(12, 6 * scale_factor + scale_factor / 2);
        uint8_t tr = hi ? 255 : 232;
        uint8_t tg = hi ? 245 : 222;
        uint8_t tb = hi ? 196 : 198;
        if (centered) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  x0 + int(3 * sx), y0, w - int(6 * sx), h,
                                  fpx, left_lbl, 1, tr, tg, tb, rs, gs, bs);
        } else {
            int pad = int(7 * sx);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  x0 + pad, y0, w - pad * 2, h,
                                  fpx, left_lbl, 0, tr, tg, tb, rs, gs, bs);
            if (right_hint && right_hint[0]) {
                int hpx = std::max(10, 5 * scale_factor + scale_factor / 4);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      x0 + pad, y0, w - pad * 2, h,
                                      hpx, right_hint, 2,
                                      hi ? 236 : 158, hi ? 208 : 144, hi ? 136 : 118,
                                      rs, gs, bs);
            }
        }
        em.hitboxes.push_back({x0, y0, x0 + w, y0 + h, action_id});
    };

    /* ---- Page 1: Main Integrated Pause Menu (9 items) ---- */
    if (em.page == RuntimeState::EscMenuPage::Main) {
        draw_card(74, 8, 172, 184, std::string(game_title) + "遊戲選單", -1);

        struct MainItem { const char *label; const char *hint; bool danger; int action_id; };
        static const MainItem kItems[9] = {
            {"繼續遊戲",         "Esc",       false, 0},
            {"存檔管理",         "多槽存檔",  false, 1},
            {"讀檔管理",         "多槽讀檔",  false, 2},
            {"探索地圖",         "按 Tab",    false, 3},
            {"冒險日誌",         "按 J 開啟", false, 4},
            {"夥伴物品交換",     "按 I 開啟", false, 8},
            {"按鍵與操作說明",   "5 頁速查",  false, 5},
            {"即時設定",         "提示·HUD",  false, 6},
            {"離開遊戲",         "Ctrl+Q",    true,  7},
        };
        for (int i = 0; i < 9; ++i) {
            draw_action_btn(86, 27 + i * 16, 148, 14,
                            kItems[i].label, kItems[i].hint,
                            em.sel_idx == i, kItems[i].danger, kItems[i].action_id);
        }

        int fy0 = int(172 * sy), fh = int(17 * sy);
        int fpx = std::max(10, 5 * scale_factor);
        if (!em.toast_msg.empty()) {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  int(78 * sx), fy0, int(164 * sx), fh,
                                  fpx, em.toast_msg.c_str(), 1, 250, 142, 118, rs, gs, bs);
        } else {
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  int(78 * sx), fy0, int(164 * sx), fh,
                                  fpx, "↑↓ / 滑鼠選擇  ·  Enter 確認  ·  Esc 返回", 1,
                                  166, 152, 130, rs, gs, bs);
        }
        return;
    }

    /* ---- Page 10: High-Res Interactive Automap & Fog-of-War (Tab) ---- */
    if (em.page == RuntimeState::EscMenuPage::Automap) {
        const int vz = std::max(0, std::min(AutomapWorld::kNumLevels - 1, em.map_view_z));
        const int map_size = (vz == 0) ? AutomapWorld::kSurfaceSize : AutomapWorld::kUnderSize;
        const int map_mask = map_size - 1;
        const int cur_mx = (g_rt.dgroup_seg != 0) ? int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)))) : 0;
        const int cur_my = (g_rt.dgroup_seg != 0) ? int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)))) : 0;
        const int cur_mz = (g_rt.dgroup_seg != 0) ? int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)))) : 0;

        int pct10 = g_rt.automap_fow.ExploredPercentTenth(vz);
        char title_buf[128];
        const char *lvl_zh = (vz == 0) ? (is_md ? "火星地表" : "伊歐登地表")
                           : (vz == 1) ? "地下 1 層"
                           : (vz == 2) ? "地下 2 層"
                           : (vz == 3) ? "地下 3 層"
                           : (vz == 4) ? "地下 4 層" : "地下 5 層";
        if (em.map_reveal_all) {
            snprintf(title_buf, sizeof(title_buf), "探索地圖 — %s（%s · 全圖預覽）", game_title, lvl_zh);
        } else {
            snprintf(title_buf, sizeof(title_buf), "探索地圖 — %s（%s · 已探索 %d.%d%%）",
                     game_title, lvl_zh, pct10 / 10, pct10 % 10);
        }
        draw_card(8, 6, 304, 188, title_buf, 899);

        /* Toolbar row: Level Tabs (left) | Zoom Pills (mid) | Center + Fog Toggle (right) */
        auto draw_pill = [&](int vx0, int vy0, int vw, int vh, const char *label,
                             bool active, bool dim, bool dot, int action_id) {
            int rx0 = int(vx0 * sx), ry0 = int(vy0 * sy);
            int rw = int(vw * sx), rh = int(vh * sy);
            bool hov = (g_rt.mouse_surf_x >= rx0 && g_rt.mouse_surf_x < rx0 + rw &&
                        g_rt.mouse_surf_y >= ry0 && g_rt.mouse_surf_y < ry0 + rh);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                       active ? 92 : (hov ? 58 : (dim ? 24 : 34)),
                       active ? 68 : (hov ? 46 : (dim ? 20 : 27)),
                       active ? 28 : (hov ? 26 : (dim ? 16 : 20)), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                             active ? bd_t : 1,
                             active ? 242 : (hov ? 186 : (dim ? 64 : 92)),
                             active ? 202 : (hov ? 148 : (dim ? 54 : 74)),
                             active ? 100 : (hov ? 78  : (dim ? 40 : 48)), rs, gs, bs);
            int pfpx = std::max(10, 5 * scale_factor + scale_factor / 4);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, pfpx, label, 1,
                                  active ? 255 : (hov ? 244 : (dim ? 132 : 204)),
                                  active ? 242 : (hov ? 226 : (dim ? 122 : 190)),
                                  active ? 176 : (hov ? 172 : (dim ? 104 : 158)), rs, gs, bs);
            if (dot) {
                int ds = std::max(3, scale_factor + 1);
                FillRect32(out_base, out_w, out_h, out_pitch,
                           rx0 + rw - ds - 2, ry0 + 2, ds, ds, 255, 218, 68, rs, gs, bs);
            }
            em.hitboxes.push_back({rx0, ry0, rx0 + rw, ry0 + rh, action_id});
        };

        static const char *kLvlLabels[6] = {"地表", "B1", "B2", "B3", "B4", "B5"};
        int lx = 14;
        for (int z = 0; z < 6; ++z) {
            int lw = (z == 0) ? 26 : 19;
            bool visited = (z == cur_mz) || g_rt.automap_fow.HasAnyExplored(z);
            draw_pill(lx, 24, lw, 12, kLvlLabels[z], vz == z, !visited && !em.map_reveal_all, z == cur_mz, 800 + z);
            lx += lw + 2;
        }
        /* Zoom pills */
        draw_pill(156, 24, 19, 12, "1x", em.map_zoom == 1, false, false, 810);
        draw_pill(177, 24, 19, 12, "2x", em.map_zoom == 2, false, false, 811);
        draw_pill(198, 24, 19, 12, "4x", em.map_zoom == 4, false, false, 812);
        /* Action pills */
        draw_pill(224, 24, 34, 12, "置中", false, false, false, 820);
        draw_pill(260, 24, 46, 12, em.map_reveal_all ? "切回迷霧" : "顯示全圖",
                  em.map_reveal_all, false, false, 821);

        /* Map Viewport */
        const int vp_x0 = int(14 * sx);
        const int vp_y0 = int(39 * sy);
        const int vp_w  = int(292 * sx);
        const int vp_h  = int(134 * sy);
        em.map_vp_x0 = vp_x0;
        em.map_vp_y0 = vp_y0;
        em.map_vp_w  = vp_w;
        em.map_vp_h  = vp_h;

        FillRect32(out_base, out_w, out_h, out_pitch, vp_x0, vp_y0, vp_w, vp_h, 18, 16, 14, rs, gs, bs);

        if (!g_rt.automap_world.IsLoaded()) {
            int efpx = std::max(12, 6 * scale_factor);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, vp_x0, vp_y0, vp_w, vp_h,
                                  efpx, "尚未載入地圖資料（請先進入遊戲世界）", 1,
                                  210, 190, 150, rs, gs, bs);
        } else {
            const double px_per_tile_x = double(em.map_zoom) * sx;
            const double px_per_tile_y = double(em.map_zoom) * sy;
            const double half_tiles_x = (double(vp_w) * 0.5) / px_per_tile_x;
            const double half_tiles_y = (double(vp_h) * 0.5) / px_per_tile_y;
            const double top_left_tx = double(em.map_center_x) - half_tiles_x;
            const double top_left_ty = double(em.map_center_y) - half_tiles_y;
            const bool same_level = (vz == cur_mz);
            const int area_x = (cur_mx - 16) & map_mask;
            const int area_y = (cur_my - 16) & map_mask;

            /* Fast row/col scanline terrain renderer */
            const int x_end = std::min(int(out_w), vp_x0 + vp_w);
            const int y_end = std::min(int(out_h), vp_y0 + vp_h);
            const int x_beg = std::max(0, vp_x0);
            const int y_beg = std::max(0, vp_y0);

            /* Precompute per-column world tile X + quadrant X */
            std::vector<int> col_tx(size_t(std::max(0, x_end - x_beg)));
            std::vector<int> col_qx(size_t(std::max(0, x_end - x_beg)));
            for (int px = x_beg; px < x_end; ++px) {
                double fx = top_left_tx + double(px - vp_x0) / px_per_tile_x;
                int tx = int(std::floor(fx));
                col_tx[size_t(px - x_beg)] = tx & map_mask;
                col_qx[size_t(px - x_beg)] = ((fx - std::floor(fx)) >= 0.5) ? 1 : 0;
            }

            const bool use_quad = (em.map_zoom >= 4);
            for (int py = y_beg; py < y_end; ++py) {
                double fy = top_left_ty + double(py - vp_y0) / px_per_tile_y;
                int ty = int(std::floor(fy)) & map_mask;
                int qy = ((fy - std::floor(fy)) >= 0.5) ? 1 : 0;
                bool grid_y = ((ty & 31) == 0);
                uint8_t *dst_row = out_base + size_t(py) * out_pitch;

                for (int px = x_beg; px < x_end; ++px) {
                    int tx = col_tx[size_t(px - x_beg)];
                    bool explored = em.map_reveal_all || g_rt.automap_fow.IsExplored(tx, ty, vz);
                    uint8_t r, g, b;
                    if (!explored) {
                        bool grid = grid_y || ((tx & 31) == 0);
                        r = grid ? 28 : 20;
                        g = grid ? 25 : 18;
                        b = grid ? 22 : 16;
                    } else {
                        uint8_t tile = g_rt.automap_world.GetTileAt(tx, ty, vz);
                        if (use_quad) {
                            g_rt.automap_world.GetTileQuadRgb(tile, col_qx[size_t(px - x_beg)], qy, r, g, b);
                        } else {
                            g_rt.automap_world.GetTileRgb(tile, r, g, b);
                        }
                        /* Subtle brightness cue: full 100% inside live 40x40 area, 84% outside */
                        if (!same_level ||
                            (((tx - area_x) & map_mask) >= 40) ||
                            (((ty - area_y) & map_mask) >= 40)) {
                            r = uint8_t((int(r) * 214) >> 8);
                            g = uint8_t((int(g) * 214) >> 8);
                            b = uint8_t((int(b) * 214) >> 8);
                        }
                    }
                    WritePixel32(dst_row + size_t(px) * 4, r, g, b, rs, gs, bs);
                }
            }

            /* Helper: map world (tx, ty) -> viewport pixel (if visible) */
            auto world_to_vp = [&](int tx, int ty, int &ox, int &oy) -> bool {
                int dx = (tx - em.map_center_x) & map_mask;
                if (dx > map_size / 2) dx -= map_size;
                int dy = (ty - em.map_center_y) & map_mask;
                if (dy > map_size / 2) dy -= map_size;
                ox = vp_x0 + int((half_tiles_x + double(dx) + 0.5) * px_per_tile_x);
                oy = vp_y0 + int((half_tiles_y + double(dy) + 0.5) * px_per_tile_y);
                return (ox >= vp_x0 + 2 && ox < vp_x0 + vp_w - 2 &&
                        oy >= vp_y0 + 2 && oy < vp_y0 + vp_h - 2);
            };

            /* Draw live NPCs & party members on the currently viewed level */
            int hover_npc = -1;
            int hover_npc_dist2 = 999999;
            const bool mouse_in_vp = (g_rt.mouse_surf_x >= vp_x0 && g_rt.mouse_surf_x < vp_x0 + vp_w &&
                                      g_rt.mouse_surf_y >= vp_y0 && g_rt.mouse_surf_y < vp_y0 + vp_h);

            if (g_rt.dgroup_seg != 0) {
                /* Identify party NPC IDs */
                bool is_party_id[256] = {};
                int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
                if (psz > 8) psz = 8;
                for (int k = 0; k < psz; ++k) {
                    uint8_t pid = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + k)));
                    is_party_id[pid] = true;
                }

                int dot_r = std::max(2, (em.map_zoom >= 4 ? 3 : 2) * scale_factor / 2);
                for (int npc = 0; npc < 256; ++npc) {
                    uint16_t shape = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + npc * 2)));
                    if ((shape & 0x3FFu) == 0) continue;
                    uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
                    if ((ost & 0x18u) != 0) continue;
                    uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
                    if ((nst & 0x10u) != 0) continue; /* dead */
                    PhysPt pos_pt = PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjPos + npc * 3));
                    uint8_t b0 = mem_readb(pos_pt);
                    uint8_t b1 = mem_readb(pos_pt + 1);
                    uint8_t b2 = mem_readb(pos_pt + 2);
                    int nz = (b2 >> 4) & 0x0F;
                    if (nz != vz) continue;
                    int nx = (int(b0) | (int(b1 & 0x03) << 8)) & map_mask;
                    int ny = ((int(b1) >> 2) | (int(b2 & 0x0F) << 6)) & map_mask;
                    if (!em.map_reveal_all && !g_rt.automap_fow.IsExplored(nx, ny, vz)) continue;

                    int sx_p = 0, sy_p = 0;
                    if (!world_to_vp(nx, ny, sx_p, sy_p)) continue;

                    bool hostile = ((nst & 0x20u) != 0) && !is_party_id[npc];
                    uint8_t cr = is_party_id[npc] ? 255 : (hostile ? 244 : 84);
                    uint8_t cg = is_party_id[npc] ? 214 : (hostile ? 74  : 234);
                    uint8_t cb = is_party_id[npc] ? 78  : (hostile ? 70  : 214);
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               sx_p - dot_r - 1, sy_p - dot_r - 1, dot_r * 2 + 3, dot_r * 2 + 3,
                               14, 12, 10, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               sx_p - dot_r, sy_p - dot_r, dot_r * 2 + 1, dot_r * 2 + 1,
                               cr, cg, cb, rs, gs, bs);

                    if (mouse_in_vp) {
                        int ddx = sx_p - g_rt.mouse_surf_x;
                        int ddy = sy_p - g_rt.mouse_surf_y;
                        int d2 = ddx * ddx + ddy * ddy;
                        int hit_rad = std::max(8, dot_r * 3);
                        if (d2 <= hit_rad * hit_rad && d2 < hover_npc_dist2) {
                            hover_npc_dist2 = d2;
                            hover_npc = npc;
                        }
                    }
                }
            }

            /* Pulsing Party Leader Crosshair + Diamond */
            if (same_level) {
                int px_c = 0, py_c = 0;
                if (world_to_vp(cur_mx & map_mask, cur_my & map_mask, px_c, py_c)) {
                    bool pulse = ((g_rt.automap_frame_tick / 18u) & 1u) == 0;
                    int arm = std::max(4, 3 * scale_factor);
                    int r_in = std::max(2, scale_factor + (pulse ? 1 : 0));
                    FillRect32(out_base, out_w, out_h, out_pitch, px_c - arm, py_c - 1, arm * 2 + 1, 3, 18, 14, 10, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px_c - 1, py_c - arm, 3, arm * 2 + 1, 18, 14, 10, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px_c - arm + 1, py_c, arm * 2 - 1, 1, 255, 224, 88, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch, px_c, py_c - arm + 1, 1, arm * 2 - 1, 255, 224, 88, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               px_c - r_in - 1, py_c - r_in - 1, r_in * 2 + 3, r_in * 2 + 3, 20, 14, 8, rs, gs, bs);
                    FillRect32(out_base, out_w, out_h, out_pitch,
                               px_c - r_in, py_c - r_in, r_in * 2 + 1, r_in * 2 + 1,
                               255, pulse ? 248 : 216, pulse ? 176 : 74, rs, gs, bs);
                }
            }

            /* Mini Compass Badge (top-right inside viewport) */
            {
                int cw = int(20 * sx), ch = int(14 * sy);
                int cx = vp_x0 + vp_w - cw - int(4 * sx), cy = vp_y0 + int(4 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, cx, cy, cw, ch, 20, 17, 14, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, cx, cy, cw, ch, 1, 152, 126, 74, rs, gs, bs);
                int cfpx = std::max(10, 5 * scale_factor);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, cx, cy, cw, ch, cfpx, "↑北", 1,
                                      244, 214, 128, rs, gs, bs);
            }

            /* Legend Pill (bottom-left inside viewport) */
            {
                int lw = int(112 * sx), lh = int(12 * sy);
                int lx0 = vp_x0 + int(4 * sx), ly0 = vp_y0 + vp_h - lh - int(4 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, lx0, ly0, lw, lh, 18, 15, 13, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, lx0, ly0, lw, lh, 1, 96, 82, 58, rs, gs, bs);
                int ds = std::max(4, 2 * scale_factor);
                int lfpx = std::max(9, 4 * scale_factor + scale_factor / 2);
                int cur_x = lx0 + int(4 * sx);
                int mid_y = ly0 + (lh - ds) / 2;
                auto add_leg = [&](uint8_t r, uint8_t g, uint8_t b, const char *txt, int wv) {
                    FillRect32(out_base, out_w, out_h, out_pitch, cur_x, mid_y, ds, ds, r, g, b, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, cur_x + ds + 3, ly0, int(wv * sx), lh,
                                          lfpx, txt, 0, 218, 206, 182, rs, gs, bs);
                    cur_x += ds + 3 + int(wv * sx);
                };
                add_leg(255, 224, 84,  "隊伍", 26);
                add_leg(84,  234, 214, "人物", 26);
                add_leg(244, 74,  70,  "敵人", 26);
            }

            /* Live Hover Inspection Pill (top-left inside viewport) */
            if (mouse_in_vp) {
                double fx = top_left_tx + double(g_rt.mouse_surf_x - vp_x0) / px_per_tile_x;
                double fy = top_left_ty + double(g_rt.mouse_surf_y - vp_y0) / px_per_tile_y;
                int htx = int(std::floor(fx)) & map_mask;
                int hty = int(std::floor(fy)) & map_mask;
                bool hexp = em.map_reveal_all || g_rt.automap_fow.IsExplored(htx, hty, vz);

                std::string label;
                if (hover_npc >= 0) {
                    std::string nm = LookupObjDisplayNameZh(int16_t(hover_npc));
                    if (nm.empty()) nm = "人物";
                    label = nm;
                } else if (!hexp) {
                    label = "未探索區域";
                } else {
                    uint8_t tile = g_rt.automap_world.GetTileAt(htx, hty, vz);
                    std::string raw_t = g_rt.look_table.LookupTile(tile);
                    std::string clean_t = CleanLookLzcSingular(raw_t);
                    std::string zh_t;
                    if (!clean_t.empty() && g_rt.pack.LookupObject(-1, clean_t, zh_t)) {
                        label = zh_t;
                    } else if (!clean_t.empty()) {
                        label = clean_t;
                    } else {
                        label = "地形";
                    }
                }
                char coord_buf[128];
                if (is_md && vz == 0) {
                    snprintf(coord_buf, sizeof(coord_buf), "%s  (%d, %d)  %s",
                             label.c_str(), htx, hty, FormatMarsLatLonZh(htx, hty).c_str());
                } else {
                    snprintf(coord_buf, sizeof(coord_buf), "%s  (%d, %d)", label.c_str(), htx, hty);
                }
                int hfpx = std::max(10, 5 * scale_factor);
                int tw = 0;
                {
                    std::vector<uint32_t> cps;
                    if (DecodeUtf8Strict(coord_buf, cps)) {
                        for (uint32_t cp : cps) tw += g_rt.font.GetGlyph(hfpx, cp).advance_px;
                    }
                }
                int bw = std::min(vp_w - int(32 * sx), tw + int(12 * sx));
                int bh = int(14 * sy);
                int bx = vp_x0 + int(4 * sx), by = vp_y0 + int(4 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 20, 17, 14, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 1, 184, 152, 86, rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx + int(5 * sx), by, bw - int(8 * sx), bh,
                                      hfpx, coord_buf, 0, 248, 232, 182, rs, gs, bs);
            }
        }
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, vp_x0, vp_y0, vp_w, vp_h, bd_t, 142, 118, 72, rs, gs, bs);

        /* Bottom Status & Help Bar */
        int fy0 = int(175 * sy), fh = int(16 * sy);
        int fpx = std::max(10, 5 * scale_factor);
        char pbuf[128];
        if (is_md && cur_mz == 0) {
            snprintf(pbuf, sizeof(pbuf), "隊伍 (%d,%d) %s",
                     cur_mx & 0x3FF, cur_my & 0x3FF, FormatMarsLatLonZh(cur_mx, cur_my).c_str());
        } else {
            snprintf(pbuf, sizeof(pbuf), "隊伍 (%d,%d) Z%d", cur_mx, cur_my, cur_mz);
        }
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, int(14 * sx), fy0, int(120 * sx), fh,
                              fpx, pbuf, 0, 236, 208, 128, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, int(116 * sx), fy0, int(190 * sx), fh,
                              fpx,
                              g_rt.gamepad.mode_active
                                  ? "[LT/RT]樓層 · [LB/RB]縮放 · [Y]置中 · [X]全圖 · [B]返回"
                                  : "方向鍵平移 · []樓層 · 滾輪縮放 · Space置中 · F迷霧 · Tab關閉",
                              2, 170, 156, 134, rs, gs, bs);
        return;
    }

    /* ---- Page 7 / 8: Multi-Slot Save & Load Manager (Route A Native SAVEGAME) ---- */
    if (em.page == RuntimeState::EscMenuPage::SaveSlots ||
        em.page == RuntimeState::EscMenuPage::LoadSlots) {
        const bool is_save = (em.page == RuntimeState::EscMenuPage::SaveSlots);
        draw_card(12, 10, 296, 180,
                  is_save ? (std::string("多槽存檔管理 — ") + game_title)
                          : (std::string("多槽讀檔管理 — ") + game_title),
                  is_save ? 499 : 599);

        auto draw_slot_card = [&](int vx0, int vy0, int vw, int vh, int sid, int action_id) {
            const RuntimeState::SaveSlotMeta *m =
                (sid >= 0 && sid < int(g_rt.cached_slots.size())) ? &g_rt.cached_slots[size_t(sid)] : nullptr;
            bool exists = (m && m->exists);
            bool disabled = (!is_save && !exists);
            int x0 = int(vx0 * sx), y0 = int(vy0 * sy);
            int w = int(vw * sx), h = int(vh * sy);
            bool hov = !disabled &&
                       (g_rt.mouse_surf_x >= x0 && g_rt.mouse_surf_x < x0 + w &&
                        g_rt.mouse_surf_y >= y0 && g_rt.mouse_surf_y < y0 + h);
            bool hi = !disabled && ((em.slot_sel == sid) || hov);

            uint8_t br = disabled ? 26 : (hi ? 78 : (exists ? 40 : 30));
            uint8_t bg = disabled ? 22 : (hi ? 58 : (exists ? 32 : 24));
            uint8_t bb = disabled ? 18 : (hi ? 26 : (exists ? 22 : 18));
            uint8_t or_c = disabled ? 64 : (hi ? 242 : (exists ? 132 : 84));
            uint8_t og_c = disabled ? 54 : (hi ? 200 : (exists ? 104 : 68));
            uint8_t ob_c = disabled ? 40 : (hi ? 98  : (exists ? 58  : 46));
            FillRect32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, br, bg, bb, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, x0, y0, w, h, hi ? bd_t : 1, or_c, og_c, ob_c, rs, gs, bs);
            if (hi) {
                FillRect32(out_base, out_w, out_h, out_pitch, x0 + bd_t, y0 + bd_t,
                           std::max(2, scale_factor), h - 2 * bd_t, or_c, og_c, ob_c, rs, gs, bs);
            }

            int pad = int(5 * sx);
            int tfpx = std::max(10, 5 * scale_factor + scale_factor / 2);
            int sfpx = std::max(9,  4 * scale_factor + scale_factor / 2);
            std::string title = m ? m->title : SlotDisplayTitle(sid);
            std::string ts = exists ? m->timestamp : "（空槽位）";

            if (vh <= 18) {
                /* Compact full-width strip (slot 0: native SAVEGAME) */
                std::string left = title + (exists ? (" · " + m->area_label) : " · 尚無存檔");
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, x0 + pad, y0, w - pad * 2, h,
                                      tfpx, left.c_str(), 0,
                                      disabled ? 124 : (hi ? 255 : 238),
                                      disabled ? 116 : (hi ? 244 : 224),
                                      disabled ? 104 : (hi ? 192 : 190), rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, x0 + pad, y0, w - pad * 2, h,
                                      sfpx, ts.c_str(), 2,
                                      disabled ? 108 : 196, disabled ? 100 : 182, disabled ? 90 : 148, rs, gs, bs);
            } else {
                int r1h = h / 2;
                int r2h = h - r1h;
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, x0 + pad, y0 + 1, w - pad * 2, r1h,
                                      tfpx, title.c_str(), 0,
                                      disabled ? 124 : (hi ? 255 : 244),
                                      disabled ? 116 : (hi ? 242 : 222),
                                      disabled ? 104 : (hi ? 176 : 172), rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, x0 + pad, y0 + 1, w - pad * 2, r1h,
                                      sfpx, ts.c_str(), 2,
                                      exists ? (hi ? 236 : 182) : 132,
                                      exists ? (hi ? 210 : 168) : 122,
                                      exists ? (hi ? 142 : 136) : 108, rs, gs, bs);
                std::string info;
                if (exists && m) {
                    if (!m->leader.empty()) {
                        char b[128];
                        snprintf(b, sizeof(b), "%s(%d人) · %s (%d,%d)",
                                 m->leader.c_str(), std::max(1, m->party_size),
                                 m->area_label.c_str(), m->map_x, m->map_y);
                        info = b;
                    } else {
                        info = m->area_label;
                    }
                    if (!m->game_time.empty()) info += " · " + m->game_time;
                } else {
                    info = is_save ? "點擊立即存入此槽位（不覆蓋原版其他槽）" : "尚無存檔紀錄";
                }
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, x0 + pad, y0 + r1h - 1, w - pad * 2, r2h,
                                      sfpx, info.c_str(), 0,
                                      disabled ? 106 : (exists ? 212 : 148),
                                      disabled ? 98  : (exists ? 204 : 138),
                                      disabled ? 88  : (exists ? 184 : 120), rs, gs, bs);
            }
            if (!disabled) {
                em.hitboxes.push_back({x0, y0, x0 + w, y0 + h, action_id});
            }
        };

        if (is_save) {
            /* 2 cols x 3 rows for manual slots 1..6 */
            for (int i = 0; i < 6; ++i) {
                int col = i % 2, row = i / 2;
                int vx0 = 18 + col * 144;
                int vy0 = 31 + row * 38;
                draw_slot_card(vx0, vy0, 140, 34, i + 1, 401 + i);
            }
            /* Bottom quick native save bar */
            draw_slot_card(18, 148, 284, 17, 0, 400);
        } else {
            /* Top live SAVEGAME bar */
            draw_slot_card(18, 29, 284, 15, 0, 500);
            /* 2 cols x 4 rows for manual slots 1..6 + auto backups 7..8 */
            for (int i = 0; i < 8; ++i) {
                int col = i % 2, row = i / 2;
                int vx0 = 18 + col * 144;
                int vy0 = 47 + row * 30;
                draw_slot_card(vx0, vy0, 140, 27, i + 1, 501 + i);
            }
        }

        int fpx = std::max(10, 5 * scale_factor);
        const char *footer = !em.toast_msg.empty()
                                 ? em.toast_msg.c_str()
                                 : (is_save ? "點擊槽位或按 1–6 儲存（同步更新原版 SAVEGAME 與自動備份）"
                                            : "點擊槽位或按 0–8 讀取（讀檔前自動保留原版存檔安全備份）");
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(18 * sx), int(172 * sy), int(284 * sx), int(14 * sy),
                              fpx, footer, 1,
                              !em.toast_msg.empty() ? 250 : 166,
                              !em.toast_msg.empty() ? 142 : 152,
                              !em.toast_msg.empty() ? 118 : 130, rs, gs, bs);
        return;
    }

    /* ---- Page 9: Adventure Journal (3 Tabs: Dialogue Log / Clues / Party Overview) ---- */
    if (em.page == RuntimeState::EscMenuPage::Journal) {
        draw_card(12, 10, 296, 180, std::string("冒險日誌 — ") + game_title, 699);

        static const char *kJTabs[3] = {"1 對話紀錄", "2 已發現線索", "3 冒險概況"};
        int tab_x0 = 18, tab_y0 = 29, tab_gap = 4;
        int tab_w = (284 - tab_gap * 2) / 3;
        int tab_h = 13;
        int tab_fpx = std::max(11, 5 * scale_factor + scale_factor / 2);
        for (int t = 0; t < 3; ++t) {
            int vx = tab_x0 + t * (tab_w + tab_gap);
            int rx0 = int(vx * sx), ry0 = int(tab_y0 * sy);
            int rw = int(tab_w * sx), rh = int(tab_h * sy);
            bool active = (em.journal_tab == t);
            bool hov = (g_rt.mouse_surf_x >= rx0 && g_rt.mouse_surf_x < rx0 + rw &&
                        g_rt.mouse_surf_y >= ry0 && g_rt.mouse_surf_y < ry0 + rh);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                       active ? 92 : (hov ? 58 : 34),
                       active ? 68 : (hov ? 46 : 27),
                       active ? 28 : (hov ? 26 : 20), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                             active ? bd_t : 1,
                             active ? 242 : (hov ? 186 : 92),
                             active ? 202 : (hov ? 148 : 74),
                             active ? 100 : (hov ? 78 : 48), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  rx0, ry0, rw, rh, tab_fpx, kJTabs[t], 1,
                                  active ? 255 : (hov ? 244 : 196),
                                  active ? 242 : (hov ? 226 : 182),
                                  active ? 176 : (hov ? 172 : 152), rs, gs, bs);
            em.hitboxes.push_back({rx0, ry0, rx0 + rw, ry0 + rh, 600 + t});
        }

        if (em.journal_tab == 0) {
            /* Tab 1: Dialogue History grouped by NPC */
            int lx0 = int(18 * sx), ly0 = int(45 * sy), lw = int(86 * sx), lh = int(126 * sy);
            int rx0 = int(108 * sx), ry0 = int(45 * sy), rw = int(194 * sx), rh = int(126 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, lx0, ly0, lw, lh, 18, 14, 10, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, lx0, ly0, lw, lh, 1, 86, 68, 42, rs, gs, bs);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, 18, 14, 10, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh, 1, 86, 68, 42, rs, gs, bs);

            int total_npcs = int(g_rt.journal_npcs.size());
            if (total_npcs == 0) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      rx0 + int(8 * sx), ry0, rw - int(16 * sx), rh,
                                      std::max(11, 5 * scale_factor + scale_factor / 2),
                                      "尚未記錄任何對話（與人物交談後將自動歸檔至此）", 1,
                                      166, 152, 130, rs, gs, bs);
            } else {
                if (em.journal_npc_sel < 0) em.journal_npc_sel = 0;
                if (em.journal_npc_sel >= total_npcs) em.journal_npc_sel = total_npcs - 1;
                if (em.journal_npc_scroll > std::max(0, total_npcs - 8)) {
                    em.journal_npc_scroll = std::max(0, total_npcs - 8);
                }
                int nfpx = std::max(10, 5 * scale_factor);
                int row_h = int(14 * sy);
                int vis_n = std::min(8, total_npcs - em.journal_npc_scroll);
                for (int r = 0; r < vis_n; ++r) {
                    int idx = em.journal_npc_scroll + r;
                    const auto &npc = g_rt.journal_npcs[size_t(idx)];
                    int ny0 = ly0 + int(2 * sy) + r * row_h;
                    bool sel = (idx == em.journal_npc_sel);
                    bool hov = (g_rt.mouse_surf_x >= lx0 + 2 && g_rt.mouse_surf_x < lx0 + lw - 2 &&
                                g_rt.mouse_surf_y >= ny0 && g_rt.mouse_surf_y < ny0 + row_h - 1);
                    if (sel || hov) {
                        FillRect32(out_base, out_w, out_h, out_pitch, lx0 + 2, ny0, lw - 4, row_h - 1,
                                   sel ? 82 : 48, sel ? 60 : 38, sel ? 26 : 22, rs, gs, bs);
                    }
                    std::string lbl = npc.name_zh;
                    char cnt[16];
                    snprintf(cnt, sizeof(cnt), "(%zu)", npc.lines.size());
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                          lx0 + int(4 * sx), ny0, lw - int(22 * sx), row_h - 1,
                                          nfpx, lbl.c_str(), 0,
                                          sel ? 255 : 228, sel ? 242 : 216, sel ? 180 : 192, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                          lx0 + lw - int(20 * sx), ny0, int(18 * sx), row_h - 1,
                                          std::max(9, 4 * scale_factor + scale_factor / 2), cnt, 2,
                                          sel ? 236 : 148, sel ? 204 : 136, sel ? 132 : 114, rs, gs, bs);
                    em.hitboxes.push_back({lx0 + 2, ny0, lx0 + lw - 2, ny0 + row_h - 1, 700 + idx});
                }
                /* Optional NPC list up/down buttons */
                if (total_npcs > 8) {
                    int bx = lx0 + 2, by = ly0 + lh - int(11 * sy), bw2 = (lw - 6) / 2, bh2 = int(10 * sy);
                    FillRect32(out_base, out_w, out_h, out_pitch, bx, by, bw2, bh2, 42, 34, 24, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx, by, bw2, bh2, nfpx, "▲", 1, 224, 206, 160, rs, gs, bs);
                    em.hitboxes.push_back({bx, by, bx + bw2, by + bh2, 610});
                    FillRect32(out_base, out_w, out_h, out_pitch, bx + bw2 + 2, by, bw2, bh2, 42, 34, 24, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bx + bw2 + 2, by, bw2, bh2, nfpx, "▼", 1, 224, 206, 160, rs, gs, bs);
                    em.hitboxes.push_back({bx + bw2 + 2, by, bx + lw - 4, by + bh2, 611});
                }

                /* Selected NPC Dialogue History (word-wrapped UTF-8) */
                const auto &sel_npc = g_rt.journal_npcs[size_t(em.journal_npc_sel)];
                int hdr_h = int(14 * sy);
                FillRect32(out_base, out_w, out_h, out_pitch, rx0 + 1, ry0 + 1, rw - 2, hdr_h, 34, 27, 19, rs, gs, bs);
                std::string nhdr = sel_npc.name_zh;
                if (!sel_npc.last_time.empty()) nhdr += "  ·  最後交談：" + sel_npc.last_time;
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      rx0 + int(5 * sx), ry0 + 1, rw - int(10 * sx), hdr_h,
                                      std::max(10, 5 * scale_factor + scale_factor / 4),
                                      nhdr.c_str(), 0, 246, 214, 128, rs, gs, bs);

                int txt_fpx = std::max(10, 5 * scale_factor + scale_factor / 4);
                int txt_lh = txt_fpx + std::max(4, 2 * scale_factor);
                int max_tw = rw - int(12 * sx);
                auto meas = g_rt.font.MakeMeasurer(txt_fpx);
                std::vector<std::string> wrapped;
                /* Show newest entries first or chronological; chronological reads like a conversation */
                for (const auto &jl : sel_npc.lines) {
                    std::string prefix = "• ";
                    CommitResult cr = ValidateAndLayout({{prefix + jl.text, SpanStyle::Normal}}, max_tw, meas, 32);
                    if (cr.committed) {
                        for (const auto &sl : cr.lines) {
                            std::string u8;
                            for (const auto &ch : sl.chars) AppendUtf8Codepoint(u8, ch.cp);
                            wrapped.push_back(std::move(u8));
                        }
                    }
                }
                int body_y0 = ry0 + hdr_h + int(3 * sy);
                int body_h = rh - hdr_h - int(6 * sy);
                int max_rows = std::max(1, body_h / txt_lh);
                int max_scr = std::max(0, int(wrapped.size()) - max_rows);
                if (em.journal_line_scroll > max_scr) em.journal_line_scroll = max_scr;
                if (em.journal_line_scroll < 0) em.journal_line_scroll = 0;
                int draw_tw = (max_scr > 0) ? (max_tw - int(6 * sx)) : max_tw;
                for (int r = 0; r < max_rows && (em.journal_line_scroll + r) < int(wrapped.size()); ++r) {
                    const std::string &ln = wrapped[size_t(em.journal_line_scroll + r)];
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                          rx0 + int(5 * sx), body_y0 + r * txt_lh, draw_tw, txt_lh,
                                          txt_fpx, ln.c_str(), 0, 234, 226, 206, rs, gs, bs);
                }
                if (max_scr > 0) {
                    int sb_w = std::max(4, int(3 * sx));
                    int sb_x = rx0 + rw - sb_w - int(3 * sx);
                    int sb_y = body_y0;
                    int sb_h = body_h;
                    FillRect32(out_base, out_w, out_h, out_pitch, sb_x, sb_y, sb_w, sb_h, 34, 28, 20, rs, gs, bs);
                    int th = std::max(int(12 * sy), (sb_h * max_rows) / std::max(1, int(wrapped.size())));
                    if (th > sb_h) th = sb_h;
                    int ty = sb_y + ((sb_h - th) * em.journal_line_scroll) / max_scr;
                    FillRect32(out_base, out_w, out_h, out_pitch, sb_x + 1, ty, std::max(2, sb_w - 2), th, 198, 162, 82, rs, gs, bs);
                }
            }
        } else if (em.journal_tab == 1) {
            /* Tab 2: Discovered Topics / Clues Grid */
            int cx0 = int(18 * sx), cy0 = int(45 * sy), cw = int(284 * sx), ch = int(126 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 18, 14, 10, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 1, 86, 68, 42, rs, gs, bs);
            int total = int(g_rt.discovered_topics.size());
            char hdr[96];
            snprintf(hdr, sizeof(hdr), "已收集 %d 項話題線索（與 NPC 對話時自動比對顯示於底部線索列）", total);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  cx0 + int(6 * sx), cy0 + int(2 * sy), cw - int(12 * sx), int(12 * sy),
                                  std::max(10, 5 * scale_factor), hdr, 0, 224, 198, 134, rs, gs, bs);
            if (total == 0) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      cx0, cy0 + int(16 * sy), cw, ch - int(18 * sy),
                                      std::max(11, 5 * scale_factor + scale_factor / 2),
                                      "尚未發現新線索（對話中出現紅字關鍵詞時將自動收錄）", 1,
                                      166, 152, 130, rs, gs, bs);
            } else {
                const int cols = 3;
                const int vis_rows = 7;
                int total_rows = (total + cols - 1) / cols;
                int max_scr = std::max(0, total_rows - vis_rows);
                if (em.journal_topic_scroll > max_scr) em.journal_topic_scroll = max_scr;
                if (em.journal_topic_scroll < 0) em.journal_topic_scroll = 0;
                int pfpx = std::max(10, 5 * scale_factor);
                int cw_cell = (cw - int(16 * sx)) / cols;
                int ch_cell = int(15 * sy);
                for (int r = 0; r < vis_rows; ++r) {
                    for (int c = 0; c < cols; ++c) {
                        int idx = (em.journal_topic_scroll + r) * cols + c;
                        if (idx >= total) break;
                        const auto &dt = g_rt.discovered_topics[size_t(total - 1 - idx)]; /* newest first */
                        int px = cx0 + int(6 * sx) + c * cw_cell;
                        int py = cy0 + int(16 * sy) + r * ch_cell;
                        int pw = cw_cell - int(4 * sx);
                        int ph = ch_cell - int(2 * sy);
                        FillRect32(out_base, out_w, out_h, out_pitch, px, py, pw, ph, 42, 33, 22, rs, gs, bs);
                        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px, py, pw, ph, 1, 118, 92, 52, rs, gs, bs);
                        std::string item = dt.zh_label + " (" + dt.en_kw + ")";
                        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                              px + int(4 * sx), py, pw - int(8 * sx), ph,
                                              pfpx, item.c_str(), 0, 248, 226, 166, rs, gs, bs);
                    }
                }
            }
        } else {
            /* Tab 3: Spoiler-Free Adventure & Party Status Overview */
            int cx0 = int(18 * sx), cy0 = int(45 * sy), cw = int(284 * sx), ch = int(126 * sy);
            FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 18, 14, 10, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 1, 86, 68, 42, rs, gs, bs);

            int16_t mx = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapX)));
            int16_t my = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapY)));
            int16_t mz = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MapZ)));
            char sum[192];
            snprintf(sum, sizeof(sum), "時間：%s  ·  位置：%s (%d, %d, 層%d)  ·  人物：%zu  ·  線索：%zu",
                     FormatGameClockZh(true).c_str(), FormatCurrentAreaLabelZh().c_str(),
                     int(mx), int(my), int(mz),
                     g_rt.journal_npcs.size(), g_rt.discovered_topics.size());
            FillRect32(out_base, out_w, out_h, out_pitch, cx0 + 2, cy0 + 2, cw - 4, int(15 * sy), 36, 28, 19, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  cx0 + int(6 * sx), cy0 + 2, cw - int(12 * sx), int(15 * sy),
                                  std::max(10, 5 * scale_factor), sum, 0, 246, 222, 148, rs, gs, bs);

            /* Full Party Status Table */
            int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
            if (psz > 8) psz = 8;
            uint16_t lvl_off = mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Level));
            uint16_t lvl_seg = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Level + 2)));
            int rfpx = std::max(10, 5 * scale_factor + scale_factor / 4);
            int row_h = int(13 * sy);
            for (int i = 0; i < psz && i < 8; ++i) {
                uint8_t npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + i)));
                uint8_t hp = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_HitPoints + npc)));
                uint8_t mhp = ComputeNpcMaxHp(npc);
                uint8_t str_v = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_STREN + npc)));
                uint8_t lvl_v = (lvl_seg != 0) ? mem_readb(PhysMake(lvl_seg, uint16_t(lvl_off + npc))) : 1;
                uint8_t nst = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_NPCStatus + npc)));
                uint8_t ost = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjStatus + npc)));
                bool dead = (nst & 0x10) != 0;
                int ry = cy0 + int(20 * sy) + i * row_h;
                if (i % 2 == 1) {
                    FillRect32(out_base, out_w, out_h, out_pitch, cx0 + 4, ry, cw - 8, row_h - 1, 26, 21, 16, rs, gs, bs);
                }
                std::string nm = ReadPartyMemberNameZh(i);
                if (nm.empty()) nm = "隊員 " + std::to_string(i + 1);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      cx0 + int(8 * sx), ry, int(68 * sx), row_h - 1,
                                      rfpx, nm.c_str(), 0, 242, 232, 206, rs, gs, bs);

                /* Mini HP Bar */
                int bx = cx0 + int(78 * sx), by = ry + int(3 * sy), bw = int(76 * sx), bh = std::max(5, int(6 * sy));
                FillRect32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 42, 34, 24, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bx, by, bw, bh, 1, 92, 74, 48, rs, gs, bs);
                int eff_hp = dead ? 0 : std::min<int>(hp, mhp);
                int pct = (mhp > 0) ? (eff_hp * 100) / int(mhp) : 0;
                int fw = (mhp > 0) ? ((bw - 2) * eff_hp) / int(mhp) : 0;
                if (fw > 0 && bh > 2) {
                    FillRect32(out_base, out_w, out_h, out_pitch, bx + 1, by + 1, fw, bh - 2,
                               pct >= 60 ? 58 : (pct >= 30 ? 228 : 216),
                               pct >= 60 ? 182 : (pct >= 30 ? 166 : 58),
                               pct >= 60 ? 78 : (pct >= 30 ? 44 : 52), rs, gs, bs);
                }
                char stat_b[64];
                snprintf(stat_b, sizeof(stat_b), "HP %3d/%-3d  Lv.%d  力%d", int(hp), int(mhp), int(lvl_v), int(str_v));
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      cx0 + int(158 * sx), ry, int(92 * sx), row_h - 1,
                                      rfpx, stat_b, 0, 224, 214, 194, rs, gs, bs);
                StatusBadgeSpec st = GetPrimaryNpcStatusBadge(npc, nst, ost);
                if (st.label) {
                    int px = cx0 + int(252 * sx), pw = int(26 * sx);
                    FillRect32(out_base, out_w, out_h, out_pitch, px, ry + 1, pw, row_h - 3,
                               st.bg_r, st.bg_g, st.bg_b, rs, gs, bs);
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, px, ry + 1, pw, row_h - 3,
                                          std::max(9, 4 * scale_factor + scale_factor / 2), st.label, 1,
                                          st.fg_r, st.fg_g, st.fg_b, rs, gs, bs);
                } else {
                    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                          cx0 + int(252 * sx), ry, int(26 * sx), row_h - 1,
                                          std::max(9, 4 * scale_factor + scale_factor / 2), "正常", 1,
                                          142, 198, 146, rs, gs, bs);
                }
            }
        }

        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(18 * sx), int(174 * sy), int(284 * sx), int(13 * sy),
                              std::max(10, 5 * scale_factor),
                              g_rt.gamepad.mode_active
                                  ? "[LB/RB] 或 ←→ 切分頁  ·  ↑↓ 選人物  ·  [右搖桿 / LT RT] 翻頁捲動  ·  [B] 返回"
                                  : "1–3 / ←→ 切換分頁  ·  ↑↓ 選人物  ·  滾輪 / PgUp PgDn 捲動  ·  J 鍵關閉",
                              1, 166, 152, 130, rs, gs, bs);
        return;
    }

    /* ---- Page 2: 5-Tab In-Game Controls & Keybindings Guide ---- */
    if (em.page == RuntimeState::EscMenuPage::Controls) {
        draw_card(12, 10, 296, 180, std::string("按鍵與操作說明 — ") + game_title, 299);

        static const char *kTabs[5] = {
            "1 滑鼠移動",
            "2 指令隊伍",
            "3 對話系統",
            "4 手把操作",
            "5 進階密技",
        };
        int tab_x0 = 18, tab_y0 = 29, tab_gap = 2;
        int tab_w = (284 - tab_gap * 4) / 5;
        int tab_h = 13;
        int tab_fpx = std::max(10, 5 * scale_factor + scale_factor / 4);
        for (int t = 0; t < 5; ++t) {
            int vx = tab_x0 + t * (tab_w + tab_gap);
            int rx0 = int(vx * sx), ry0 = int(tab_y0 * sy);
            int rw = int(tab_w * sx), rh = int(tab_h * sy);
            bool active = (em.controls_tab == t);
            bool hov = (g_rt.mouse_surf_x >= rx0 && g_rt.mouse_surf_x < rx0 + rw &&
                        g_rt.mouse_surf_y >= ry0 && g_rt.mouse_surf_y < ry0 + rh);
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                       active ? 92 : (hov ? 58 : 34),
                       active ? 68 : (hov ? 46 : 27),
                       active ? 28 : (hov ? 26 : 20), rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                             active ? bd_t : 1,
                             active ? 242 : (hov ? 186 : 92),
                             active ? 202 : (hov ? 148 : 74),
                             active ? 100 : (hov ? 78 : 48), rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  rx0, ry0, rw, rh, tab_fpx, kTabs[t], 1,
                                  active ? 255 : (hov ? 244 : 196),
                                  active ? 242 : (hov ? 226 : 182),
                                  active ? 176 : (hov ? 172 : 152), rs, gs, bs);
            em.hitboxes.push_back({rx0, ry0, rx0 + rw, ry0 + rh, 200 + t});
        }

        /* Build rows for active tab */
        struct HelpRow { std::string key; std::string desc; };
        std::vector<HelpRow> rows;
        if (em.controls_tab == 0) {
            rows.push_back({"目前滑鼠模式", g_rt.u7_mouse_enabled
                                                ? "U7 現代滑鼠（可於「即時設定」切回經典 1990）"
                                                : "1990 經典滑鼠（可於「即時設定」切換 U7 現代）"});
            rows.push_back({"右鍵按住地圖", "朝游標八方向移動；準星選目標時按右鍵取消"});
            rows.push_back({"左鍵單擊",     g_rt.context_menu_enabled
                                                ? "游標旁彈出浮動指令選單；容器點「開啟內容清單」不攤開"
                                                : "察看地圖物件或背包物品（介面按鈕維持即時點擊）"});
            rows.push_back({"左鍵雙擊地圖", "友善 NPC 自動交談；門、拉桿、物件自動使用"});
            rows.push_back({"左鍵雙擊背包", "食物、藥品、書本直接使用；裝備容器穿脫／開啟"});
            rows.push_back({"左鍵拖曳物件", "拖入右側欄拾取；拖到隊友交付；拖出地面丟棄"});
            rows.push_back({"自動走近目標", "非戰鬥雙擊或拾取遠物自動走近（點擊/Esc 取消）"});
            rows.push_back({"方向鍵/小鍵盤","鍵盤八方向移動（數字鍵盤 1–9 支援斜向移動）"});
            rows.push_back({"空白鍵 Space", "原地待機跳過一回合（讓時間或隊友前進）"});
        } else if (em.controls_tab == 1) {
            rows.push_back({"A / B",        "A 攻擊目標（Attack）；B 開始或結束戰鬥模式"});
            rows.push_back({"T / L",        "T 與人物交談（Talk）；L 察看目標（Look）"});
            rows.push_back({"G / D / M",    "G 拾取（Get）；D 丟棄（Drop）；M 搬移（Move）"});
            rows.push_back({"U / R",        is_md ? "U 使用物品或機關（Use）；R 休息恢復（Rest）"
                                                  : "U 使用物品或機關（Use）；R 紮營休息（Rest）"});
            rows.push_back({"Tab / Enter",  "切換鍵盤地圖瞄準與裝備格游標；Enter 確認"});
            rows.push_back({"0 / 1 – 9",    "0 全隊集體行動；1–9 單獨控制該隊員（獨行模式）"});
            rows.push_back({"F1 – F8",      "直接查看第 1–8 名隊員的裝備與背包欄"});
            rows.push_back({"F10 或 /",     "右側面板快速切回「隊伍總覽」清單"});
            rows.push_back({"* / +- / `",   "* 切換頭像與背包；+ - 換人；` 切隊員戰鬥 AI"});
        } else if (em.controls_tab == 2) {
            rows.push_back({"點擊紅字/線索", "滑鼠點紅字或底部單列話題列（含線索、姓名、職業、再見）"});
            rows.push_back({"F5 – F9",      "鍵盤快捷詞：F5姓名 F6職業 F7再見 F8是 F9否（是/否依情境出現）"});
            rows.push_back({"滾輪 / PgUp",  "回看對話歷史（PgDn/End 往下，紅字仍可直接點）"});
            rows.push_back({"對話輸入",     "預設純英文輸入（點紅字／話題列）；取消啟動器停用IME可直打中文詞"});
            rows.push_back({"方向鍵 / E 鍵", "方向鍵遇阻也會原地轉向；按 E 開啟正前方一格互動選單"});
            rows.push_back({"純鍵盤導覽",   "對話 ←/→ 選詞 Enter 送出；瞄準時 Q 切換鎖定、E 確認"});
            rows.push_back({"P / O / I / H","P 全隊狀態屬性；O 切右上角；I 背包裝備交換；H 一鍵治療"});
            rows.push_back({"Tab / J / [ ]", "Tab 探索地圖；J 冒險日誌；[ ] 換隊員（Esc 系統總選單）"});
            rows.push_back({"Ctrl + S / R", "原版快速存檔／讀檔（Esc 選單另提供 6+2 多槽管理）"});
            rows.push_back({"Ctrl+Q / Alt+X","結束並離開遊戲（建議先儲存進度）"});
            rows.push_back({"Ctrl + Z",     is_md ? "切換遊戲音效開關；Ctrl+A 切換背景音樂開關"
                                                  : "切換遊戲音效與背景音樂開關"});
            rows.push_back({"Alt + Enter",  "切換全螢幕／視窗（Ctrl+H 切換原版指令提示）"});
        } else if (em.controls_tab == 3) {
            rows.push_back({"左搖桿 / 十字鍵", "八方向移動並支援原地轉向；選單與對話中移動焦點"});
            rows.push_back({"A / B 鍵",       "地圖：A 正前方互動、B 待機；選單/對話：A 確認、B 返回或再見"});
            rows.push_back({"X / Y 鍵",       "地圖：X 攻擊（自動鎖定敵人）、Y 背包與裝備交換"});
            rows.push_back({"LB / RB 鍵",     "地圖：LB 戰鬥模式開關、RB 全隊狀態與個人屬性；瞄準時切換鎖定"});
            rows.push_back({"LT / RT 鍵",     "地圖：LT 休息紮營、RT 一鍵治療（啟用游標時點擊）；背包：LT 察看、RT 穿脫"});
            rows.push_back({"Back / Start",   "Back 開啟探索地圖（Tab）；Start 開啟系統總選單（Esc）"});
            rows.push_back({"L3 / 原生提示",  "L3 切右上區塊；休息／槍枝模式／創角等提示會自動顯示手把對應鍵"});
            rows.push_back({"右搖桿 / R3",    "備用虛擬游標（R3 或 RT 左鍵點擊）；對話與日誌中上下捲動"});
            rows.push_back({"手把支援狀態",   g_rt.gamepad.connected ? "已偵測到 XInput 控制器（隨插即玩）" : "未偵測到手把（接上 Xbox / XInput 手把即自動啟用）"});
        } else {
            rows.push_back({"Alt + 字母",   "將 A/T/L/G/D/M/U 設為原版右鍵預設指令"});
            rows.push_back({"拖曳給夥伴",   "開夥伴背包後拖曳地面或背包物品即自動交付"});
            rows.push_back({"存檔自動備份", "可於啟動器設定頁開啟「每次啟動前備份存檔」"});
            if (g_rt.cheat_debug_keys) {
                rows.push_back({"官方密技狀態", "已啟用（按住 Alt + 右側數字鍵盤輸入三位數）"});
                if (!is_md) {
                    rows.push_back({"特里奧洛密技", "找特里奧洛輸入 cheat 領物、Other 開秘密選單"});
                    rows.push_back({"Alt+213 / 215","213 顯示座標與大範圍俯瞰；215 快轉 1 小時"});
                    rows.push_back({"Alt+214 / 224","214 傳送至指定座標；224 傳送至指定 NPC 旁"});
                    rows.push_back({"Alt + 222",    "切換穿牆模式（可搭配啟動器無敵開關測試）"});
                    rows.push_back({"Alt + 242",    "檢視／修改 NPC 對話與任務旗標（TalkFlags）"});
                } else {
                    rows.push_back({"Alt+213 / 215","213 顯示座標與大範圍俯瞰；215 快轉 1 小時"});
                    rows.push_back({"Alt+214 / 223","214 傳送至指定座標；223 傳送至指定 NPC 旁"});
                    rows.push_back({"Alt+222 / 251","222 切換穿牆模式；251 全隊體力瞬間補滿"});
                    rows.push_back({"Alt+243 / 250","243 遠端與任意 NPC 對話；250 直接生出物品"});
                    rows.push_back({"Alt + 242",    "檢視／修改 NPC 對話與任務旗標（TalkFlags）"});
                }
            } else {
                rows.push_back({"官方密技狀態", "目前關閉（可於啟動器「設定」頁勾選啟用）"});
                std::string god_clip = std::string("全隊無敵：") + (g_rt.cheat_god_mode ? "開啟" : "關閉") +
                                       "　·　穿牆模式：" + (g_rt.cheat_noclip ? "開啟" : "關閉");
                rows.push_back({"輔助密技狀態", god_clip});
                rows.push_back({"原版英文回退", "可於啟動器切回原版英文模式，存檔 100% 互通"});
                rows.push_back({"即時介面設定", "於選單「即時設定」可隨時切滑鼠、音效、HUD"});
                rows.push_back({"原版零修改",   "GOG 原版 DOS 執行檔 0 位元組修改，安全可回退"});
            }
        }

        /* Content frame */
        int cx0 = int(18 * sx), cy0 = int(45 * sy), cw = int(284 * sx), ch = int(126 * sy);
        FillRect32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 18, 14, 10, rs, gs, bs);
        DrawBoxOutline32(out_base, out_w, out_h, out_pitch, cx0, cy0, cw, ch, 1, 86, 68, 42, rs, gs, bs);

        int row_h_v = 13;
        int start_y_v = 48;
        int key_fpx = std::max(10, 5 * scale_factor + scale_factor / 4);
        int desc_fpx = std::max(11, 5 * scale_factor + scale_factor / 2);
        for (size_t i = 0; i < rows.size() && i < 9; ++i) {
            int rvy = start_y_v + int(i) * row_h_v;
            int ry = int(rvy * sy);
            int rh = int(12 * sy);
            if (i % 2 == 1) {
                FillRect32(out_base, out_w, out_h, out_pitch,
                           int(20 * sx), ry, int(280 * sx), rh, 26, 21, 16, rs, gs, bs);
            }
            /* Left Keycap Badge */
            int kx0 = int(22 * sx), kw = int(76 * sx);
            FillRect32(out_base, out_w, out_h, out_pitch, kx0, ry + 1, kw, rh - 2, 46, 36, 24, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, kx0, ry + 1, kw, rh - 2, 1, 118, 92, 52, rs, gs, bs);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  kx0 + 2, ry, kw - 4, rh,
                                  key_fpx, rows[i].key.c_str(), 1, 248, 216, 130, rs, gs, bs);
            /* Right Description */
            int dx0 = int(102 * sx), dw = int(196 * sx);
            DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                  dx0, ry, dw, rh,
                                  desc_fpx, rows[i].desc.c_str(), 0, 236, 228, 212, rs, gs, bs);
        }

        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(18 * sx), int(174 * sy), int(284 * sx), int(13 * sy),
                              std::max(10, 5 * scale_factor),
                              "← → 或 1–5 / 滾輪切換分頁  ·  點擊分頁  ·  Esc 返回遊戲選單", 1,
                              166, 152, 130, rs, gs, bs);
        return;
    }

    /* ---- Page 3: In-Game Quick Settings (Live Toggles) ---- */
    if (em.page == RuntimeState::EscMenuPage::Settings) {
        draw_card(40, 10, 240, 180, "即時設定（本次遊玩立即生效）", 399);

        bool sound_on = (g_rt.dgroup_seg != 0 && g_rt.prof.ds_SoundFlag != 0 &&
                         mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SoundFlag)) != 0);
        bool music_on = (g_rt.dgroup_seg != 0 && g_rt.prof.ds_MusicAdapter != 0 &&
                         mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MusicAdapter)) != 0);

        struct SetRow { const char *label; std::string val; bool on; bool dimmed; int action_id; };
        std::vector<SetRow> srows;
        srows.push_back({is_md ? "遊戲音效 (Ctrl+Z)" : "音效與音樂 (Ctrl+Z)",
                         sound_on ? "開啟" : "關閉", sound_on, false, 300});
        if (is_md) {
            srows.push_back({"背景音樂 (Ctrl+A)", music_on ? "開啟" : "關閉", music_on, false, 301});
        }
        srows.push_back({"滑鼠操作模式",
                         g_rt.u7_mouse_enabled ? "U7 現代滑鼠" : "1990 經典",
                         g_rt.u7_mouse_enabled, false, 302});
        srows.push_back({"左鍵浮動指令選單",
                         g_rt.context_menu_enabled ? "開啟" : "關閉",
                         g_rt.context_menu_enabled, !g_rt.u7_mouse_enabled, 310});
        srows.push_back({"U7 左鍵拖曳物件",
                         g_rt.u7_drag_enabled ? "開啟" : "關閉",
                         g_rt.u7_drag_enabled, !g_rt.u7_mouse_enabled, 303});
        srows.push_back({"U7 自動走近目標",
                         g_rt.u7_autowalk_enabled ? "開啟" : "關閉",
                         g_rt.u7_autowalk_enabled, !g_rt.u7_mouse_enabled, 304});
        srows.push_back({"U7 左鍵雙擊智慧互動",
                         g_rt.u7_dblclick_enabled ? "開啟" : "關閉",
                         g_rt.u7_dblclick_enabled, !g_rt.u7_mouse_enabled, 305});
        srows.push_back({"高解析 HUD 中文標籤",
                         g_rt.hud_labels_enabled ? "開啟" : "關閉",
                         g_rt.hud_labels_enabled, false, 306});
        const char *topic_lbl = (g_rt.topic_bar_mode == RuntimeState::TopicBarMode::Discovered) ? "線索筆記"
                              : (g_rt.topic_bar_mode == RuntimeState::TopicBarMode::AllNpc)     ? "全部話題"
                                                                                                 : "關閉";
        srows.push_back({"對話線索話題列",
                         topic_lbl,
                         g_rt.topic_bar_mode != RuntimeState::TopicBarMode::Off, false, 307});
        srows.push_back({"滑鼠懸停提示 (Tooltip)",
                         g_rt.hover_tooltip_enabled ? "開啟" : "關閉",
                         g_rt.hover_tooltip_enabled, false, 308});
        srows.push_back({"隊伍血條與狀態 HUD",
                         g_rt.party_hud_enabled ? "開啟" : "關閉",
                         g_rt.party_hud_enabled, false, 309});
        srows.push_back({"敵人血條與傷害跳字",
                         g_rt.combat_hud_enabled ? "開啟" : "關閉",
                         g_rt.combat_hud_enabled, false, 311});
        srows.push_back({"返回主選單", "", false, false, 399});

        int row_step = is_md ? 11 : 12;
        int row_h = is_md ? 9 : 10;
        int start_y = 24;
        int fpx = std::max(10, 5 * scale_factor + scale_factor / 2);
        int bpx = std::max(9,  5 * scale_factor);
        for (size_t i = 0; i < srows.size(); ++i) {
            int rx0 = int(52 * sx), ry0 = int((start_y + int(i) * row_step) * sy);
            int rw = int(216 * sx), rh = int(row_h * sy);
            bool hov = (g_rt.mouse_surf_x >= rx0 && g_rt.mouse_surf_x < rx0 + rw &&
                        g_rt.mouse_surf_y >= ry0 && g_rt.mouse_surf_y < ry0 + rh);
            bool hi = (em.sel_idx == int(i)) || hov;
            FillRect32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                       hi ? 78 : 36, hi ? 58 : 29, hi ? 25 : 21, rs, gs, bs);
            DrawBoxOutline32(out_base, out_w, out_h, out_pitch, rx0, ry0, rw, rh,
                             hi ? bd_t : 1,
                             hi ? 236 : 92, hi ? 194 : 74, hi ? 96 : 46, rs, gs, bs);

            uint8_t lr = srows[i].dimmed ? 132 : (hi ? 255 : 230);
            uint8_t lg = srows[i].dimmed ? 124 : (hi ? 244 : 220);
            uint8_t lb = srows[i].dimmed ? 112 : (hi ? 196 : 196);
            if (srows[i].val.empty()) {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      rx0, ry0, rw, rh, fpx, srows[i].label, 1, lr, lg, lb, rs, gs, bs);
            } else {
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      rx0 + int(7 * sx), ry0, rw - int(66 * sx), rh,
                                      fpx, srows[i].label, 0, lr, lg, lb, rs, gs, bs);
                /* Status pill on right */
                int pw = int(52 * sx), ph = rh - std::max(2, scale_factor / 2);
                int px0 = rx0 + rw - pw - int(4 * sx), py0 = ry0 + (rh - ph) / 2;
                uint8_t pr = srows[i].dimmed ? 42 : (srows[i].on ? 38 : 56);
                uint8_t pg = srows[i].dimmed ? 38 : (srows[i].on ? 78 : 42);
                uint8_t pb = srows[i].dimmed ? 34 : (srows[i].on ? 44 : 36);
                FillRect32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, pr, pg, pb, rs, gs, bs);
                DrawBoxOutline32(out_base, out_w, out_h, out_pitch, px0, py0, pw, ph, 1,
                                 srows[i].dimmed ? 84 : (srows[i].on ? 124 : 128),
                                 srows[i].dimmed ? 78 : (srows[i].on ? 196 : 102),
                                 srows[i].dimmed ? 70 : (srows[i].on ? 126 : 86), rs, gs, bs);
                DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                                      px0, py0, pw, ph, bpx, srows[i].val.c_str(), 1,
                                      srows[i].dimmed ? 140 : (srows[i].on ? 186 : 210),
                                      srows[i].dimmed ? 132 : (srows[i].on ? 248 : 196),
                                      srows[i].dimmed ? 122 : (srows[i].on ? 188 : 178), rs, gs, bs);
            }
            em.hitboxes.push_back({rx0, ry0, rx0 + rw, ry0 + rh, srows[i].action_id});
        }

        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(44 * sx), int(174 * sy), int(232 * sx), int(12 * sy),
                              std::max(10, 5 * scale_factor),
                              "點擊或按 Enter / ←→ 切換  ·  永久預設請由啟動器「設定」保存", 1,
                              166, 152, 130, rs, gs, bs);
        return;
    }

    /* ---- Page 4 / 5 / 6: Clean Confirmation Dialogs (Save / Load / Quit) ---- */
    if (em.page == RuntimeState::EscMenuPage::ConfirmSave ||
        em.page == RuntimeState::EscMenuPage::ConfirmLoad ||
        em.page == RuntimeState::EscMenuPage::ConfirmQuit) {
        std::string slot_lbl = SlotDisplayTitle(em.confirm_slot_id >= 0 ? em.confirm_slot_id : 0);
        const char *hdr = (em.page == RuntimeState::EscMenuPage::ConfirmSave) ? "確認覆蓋存檔"
                        : (em.page == RuntimeState::EscMenuPage::ConfirmLoad) ? "確認讀取存檔"
                                                                               : "確認離開遊戲";
        std::string l1 = (em.page == RuntimeState::EscMenuPage::ConfirmSave)
                             ? ("確定要覆蓋「" + slot_lbl + "」嗎？")
                         : (em.page == RuntimeState::EscMenuPage::ConfirmLoad)
                             ? ("確定要讀取「" + slot_lbl + "」嗎？")
                             : "確定要結束並離開遊戲嗎？";
        std::string l2 = (em.page == RuntimeState::EscMenuPage::ConfirmSave)
                             ? "將同步寫入原版 SAVEGAME、更新自動備份與該槽位。"
                         : (em.page == RuntimeState::EscMenuPage::ConfirmLoad)
                             ? "目前尚未儲存的進度將會遺失（原版檔案已先留底）。"
                             : "可選擇「儲存並離開（含自動備份）」或直接結束。";

        draw_card(54, 52, 212, 96, hdr, -1);
        int msg_fpx = std::max(12, 6 * scale_factor);
        int sub_fpx = std::max(10, 5 * scale_factor + scale_factor / 4);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(62 * sx), int(75 * sy), int(196 * sx), int(15 * sy),
                              msg_fpx, l1.c_str(), 1, 244, 236, 216, rs, gs, bs);
        DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch,
                              int(62 * sx), int(91 * sy), int(196 * sx), int(13 * sy),
                              sub_fpx, !em.toast_msg.empty() ? em.toast_msg.c_str() : l2.c_str(), 1,
                              !em.toast_msg.empty() ? 250 : 186,
                              !em.toast_msg.empty() ? 142 : 172,
                              !em.toast_msg.empty() ? 118 : 148, rs, gs, bs);

        if (em.page == RuntimeState::EscMenuPage::ConfirmSave) {
            draw_action_btn(68,  114, 86, 18, "確定儲存", nullptr, em.sel_idx == 0, false, 100, true);
            draw_action_btn(166, 114, 86, 18, "取消",     nullptr, em.sel_idx == 1, false, 101, true);
        } else if (em.page == RuntimeState::EscMenuPage::ConfirmLoad) {
            draw_action_btn(68,  114, 86, 18, "確定讀取", nullptr, em.sel_idx == 0, true,  110, true);
            draw_action_btn(166, 114, 86, 18, "取消",     nullptr, em.sel_idx == 1, false, 111, true);
        } else {
            draw_action_btn(62,  114, 66, 18, "儲存並離開", nullptr, em.sel_idx == 0, false, 120, true);
            draw_action_btn(133, 114, 62, 18, "直接離開",   nullptr, em.sel_idx == 1, true,  121, true);
            draw_action_btn(200, 114, 58, 18, "取消",       nullptr, em.sel_idx == 2, false, 122, true);
        }
        return;
    }
}

} /* namespace */

bool WOU_ZH_OnMouseWheel(int delta_lines) {
    if (!g_wou_zh_hooks_active || g_rt.is_launcher) return false;
    if (g_rt.esc_menu.IsOpen()) {
        if (g_rt.esc_menu.page == RuntimeState::EscMenuPage::Automap) {
            if (delta_lines > 0) {
                g_rt.esc_menu.map_zoom = (g_rt.esc_menu.map_zoom == 1) ? 2 : 4;
            } else if (delta_lines < 0) {
                g_rt.esc_menu.map_zoom = (g_rt.esc_menu.map_zoom == 4) ? 2 : 1;
            }
            return true;
        }
        if (g_rt.esc_menu.page == RuntimeState::EscMenuPage::Controls) {
            g_rt.esc_menu.controls_tab = (g_rt.esc_menu.controls_tab + (delta_lines > 0 ? 4 : 1)) % 5;
        } else if (g_rt.esc_menu.page == RuntimeState::EscMenuPage::Journal) {
            if (g_rt.esc_menu.journal_tab == 0) {
                /* Scroll left NPC list if physical mouse is on left column; gamepad always scrolls dialogue log */
                int split_x = int(106.0 * double(g_rt.last_out_w) / 320.0);
                if (!g_rt.gamepad.in_dispatch && g_rt.mouse_surf_x < split_x) {
                    if (delta_lines > 0 && g_rt.esc_menu.journal_npc_scroll > 0) g_rt.esc_menu.journal_npc_scroll--;
                    else if (delta_lines < 0 && g_rt.esc_menu.journal_npc_scroll + 8 < int(g_rt.journal_npcs.size())) g_rt.esc_menu.journal_npc_scroll++;
                } else {
                    g_rt.esc_menu.journal_line_scroll = std::max(0, g_rt.esc_menu.journal_line_scroll + (delta_lines > 0 ? -3 : 3));
                }
            } else if (g_rt.esc_menu.journal_tab == 1) {
                g_rt.esc_menu.journal_topic_scroll = std::max(0, g_rt.esc_menu.journal_topic_scroll + (delta_lines > 0 ? -1 : 1));
            }
        }
        return true;
    }
    if (g_rt.party_modal.open) {
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1) psz = 1;
        if (psz > 8) psz = 8;
        g_rt.party_modal.sel_member = (g_rt.party_modal.sel_member + (delta_lines > 0 ? -1 : 1) + psz) % psz;
        return true;
    }
    if (g_rt.trade_modal.open) {
        if (g_rt.mouse_surf_x < g_rt.last_out_w / 2) {
            g_rt.trade_modal.left_scroll = std::max(0, g_rt.trade_modal.left_scroll + (delta_lines > 0 ? -1 : 1));
        } else {
            g_rt.trade_modal.right_scroll = std::max(0, g_rt.trade_modal.right_scroll + (delta_lines > 0 ? -1 : 1));
        }
        return true;
    }
    if (g_rt.cont_modal.open) {
        if (g_rt.mouse_surf_x < g_rt.last_out_w / 2) {
            g_rt.cont_modal.left_scroll = std::max(0, g_rt.cont_modal.left_scroll + (delta_lines > 0 ? -1 : 1));
        } else {
            g_rt.cont_modal.right_scroll = std::max(0, g_rt.cont_modal.right_scroll + (delta_lines > 0 ? -1 : 1));
        }
        return true;
    }
    if (g_rt.ctx_menu.open) return true;
    if (!g_rt.win[2].active) return false;
    if (g_rt.win2_sb_max_scroll <= 0) return false;
    int next = g_rt.win[2].scroll_offset + delta_lines;
    if (next < 0) next = 0;
    if (next > g_rt.win2_sb_max_scroll) next = g_rt.win2_sb_max_scroll;
    g_rt.win[2].scroll_offset = next;
    return true;
}

bool WOU_ZH_IsU7ActionBusy(void) {
    return g_wou_zh_hooks_active && !g_rt.is_launcher &&
           (g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle ||
            g_rt.esc_menu.IsOpen() ||
            g_rt.ctx_menu.open ||
            g_rt.cont_modal.open ||
            g_rt.trade_modal.open ||
            g_rt.party_modal.open);
}

bool WOU_ZH_OnMouseClick(int win_x, int win_y, int surf_w, int surf_h) {
    return WOU_ZH_OnMouseButton(1, true, win_x, win_y, surf_w, surf_h);
}

bool WOU_ZH_OnMouseButton(int sdl_btn, bool is_down, int win_x, int win_y, int surf_w, int surf_h) {
    if (!g_wou_zh_hooks_active || surf_w <= 0 || surf_h <= 0) return false;
    int cx = std::max(0, std::min(surf_w - 1, win_x));
    int cy = std::max(0, std::min(surf_h - 1, win_y));
    int sx = (cx * g_rt.last_out_w) / surf_w;
    int sy = (cy * g_rt.last_out_h) / surf_h;
    int vx = (cx * 320) / surf_w;
    int vy = (cy * 200) / surf_h;
    if (vx < 0) vx = 0; else if (vx > 319) vx = 319;
    if (vy < 0) vy = 0; else if (vy > 199) vy = 199;
    g_rt.mouse_surf_x = sx;
    g_rt.mouse_surf_y = sy;
    g_rt.u7.cur_vx = vx;
    g_rt.u7.cur_vy = vy;

    /* ---- 0. Integrated In-Game Esc Menu consumes all mouse buttons while open ---- */
    if (!is_down && g_rt.esc_menu.swallow_mouse_up) {
        g_rt.esc_menu.swallow_mouse_up = false;
        return true;
    }
    if (g_rt.esc_menu.IsOpen()) {
        if (!is_down) {
            if (g_rt.esc_menu.map_dragging) {
                g_rt.esc_menu.map_dragging = false;
            }
            return true;
        }
        if (is_down) {
            if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
                g_rt.esc_menu.map_dragging = false;
                g_rt.esc_menu.swallow_mouse_up = true;
                EscMenuGoBack();
            } else if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
                bool hit_btn = false;
                for (const auto &hb : g_rt.esc_menu.hitboxes) {
                    if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                        g_rt.esc_menu.swallow_mouse_up = true;
                        EscMenuActivateAction(hb.action_id);
                        hit_btn = true;
                        break;
                    }
                }
                if (!hit_btn && g_rt.esc_menu.page == RuntimeState::EscMenuPage::Automap) {
                    auto &em = g_rt.esc_menu;
                    if (sx >= em.map_vp_x0 && sx < em.map_vp_x0 + em.map_vp_w &&
                        sy >= em.map_vp_y0 && sy < em.map_vp_y0 + em.map_vp_h) {
                        em.map_dragging = true;
                        em.map_drag_start_sx = sx;
                        em.map_drag_start_sy = sy;
                        em.map_drag_start_cx = em.map_center_x;
                        em.map_drag_start_cy = em.map_center_y;
                    }
                }
            }
        }
        return true;
    }

    /* ---- 0a0. 2-Pane Party Overview & Character Attributes Modal consumes mouse while open ---- */
    if (g_rt.party_modal.open) {
        if (!is_down) return true;
        g_rt.esc_menu.swallow_mouse_up = true;
        if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
            ClosePartyStatusModal();
        } else if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
            bool hit = false;
            for (const auto &hb : g_rt.party_modal.hitboxes) {
                if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                    PartyStatusActivateAction(hb.action_id);
                    hit = true;
                    break;
                }
            }
            if (!hit && (sx < g_rt.party_modal.panel_x0 || sx >= g_rt.party_modal.panel_x1 ||
                         sy < g_rt.party_modal.panel_y0 || sy >= g_rt.party_modal.panel_y1)) {
                ClosePartyStatusModal();
            }
        }
        return true;
    }

    /* ---- 0a. 2-Pane Party Trade Modal consumes mouse while open ---- */
    if (g_rt.trade_modal.open) {
        if (!is_down) return true;
        g_rt.esc_menu.swallow_mouse_up = true;
        if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
            ClosePartyTradeModal();
        } else if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
            bool hit = false;
            for (const auto &hb : g_rt.trade_modal.hitboxes) {
                if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                    PartyTradeActivateAction(hb.action_id);
                    hit = true;
                    break;
                }
            }
            if (!hit && (sx < g_rt.trade_modal.panel_x0 || sx >= g_rt.trade_modal.panel_x1 ||
                         sy < g_rt.trade_modal.panel_y0 || sy >= g_rt.trade_modal.panel_y1)) {
                ClosePartyTradeModal();
            }
        }
        return true;
    }

    /* ---- 0b. 2-Pane Container Loot & Stash Modal consumes mouse while open ---- */
    if (g_rt.cont_modal.open) {
        if (!is_down) return true;
        g_rt.esc_menu.swallow_mouse_up = true;
        if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
            CloseContainerModal();
        } else if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
            bool hit = false;
            for (const auto &hb : g_rt.cont_modal.hitboxes) {
                if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                    ContainerModalActivateAction(hb.action_id);
                    hit = true;
                    break;
                }
            }
            if (!hit && (sx < g_rt.cont_modal.panel_x0 || sx >= g_rt.cont_modal.panel_x1 ||
                         sy < g_rt.cont_modal.panel_y0 || sy >= g_rt.cont_modal.panel_y1)) {
                CloseContainerModal();
            }
        }
        return true;
    }

    /* ---- 0c. Floating Context Menu consumes mouse while open ---- */
    if (g_rt.ctx_menu.open) {
        if (!is_down) return true;
        g_rt.esc_menu.swallow_mouse_up = true;
        if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
            g_rt.ctx_menu.Close();
        } else if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
            bool hit = false;
            for (const auto &hb : g_rt.ctx_menu.hitboxes) {
                if (sx >= hb.x0 && sx < hb.x1 && sy >= hb.y0 && sy < hb.y1) {
                    ExecuteContextMenuAction(hb.action_id);
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                g_rt.ctx_menu.Close();
            }
        }
        return true;
    }

    /* ---- 1. Always release any U7 held state cleanly on button up ---- */
    if (!is_down) {
        if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
            if (g_rt.u7.rmb_moving) {
                g_rt.u7.rmb_moving = false;
                Mouse_ButtonReleased(0);
                return true;
            }
            if (g_rt.u7.rmb_cancel_swallow) {
                g_rt.u7.rmb_cancel_swallow = false;
                return true;
            }
            return false;
        }
        if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
            if (g_rt.u7.lmb_swallow_up) {
                g_rt.u7.lmb_swallow_up = false;
                return true;
            }
            if (g_rt.u7.lmb_down) {
                bool was_drag = g_rt.u7.lmb_dragging;
                int x0 = g_rt.u7.drag_start_vx;
                int y0 = g_rt.u7.drag_start_vy;
                auto start_zone = g_rt.u7.drag_start_zone;
                g_rt.u7.lmb_down = false;
                g_rt.u7.lmb_dragging = false;

                if (!U7IsGameplayMouseActive()) return true;

                if (was_drag) {
                    /* Drag completed: execute Move / Get / Drop (auto-walk closer if out of reach) */
                    if (start_zone == RuntimeState::U7Zone::Map) {
                        /* Snap map start point to tile center so CmdMove DirOriginX/Y matches cleanly */
                        int cx0 = ((x0 >> 4) << 4) + 8;
                        int cy0 = ((y0 >> 4) << 4) + 8;
                        int active_idx = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
                        int16_t st_disp = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay)));
                        int16_t st_mem = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember)));
                        uint8_t in_cbt = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InCombat));
                        int map_pm = U7FindPartyMemberAtMapPixel(vx, vy, -1);
                        bool same_tile = ((x0 >> 4) == (vx >> 4)) && ((y0 >> 4) == (vy >> 4));
                        if (U7IsInRightPanel(vx, vy)) {
                            int target_mem = (st_disp == 0x92 && st_mem != active_idx && in_cbt == 0)
                                                 ? int(st_mem)
                                                 : active_idx;
                            U7StartMapGetForMember(cx0, cy0, target_mem);
                        } else if (map_pm >= 0 && !same_tile && (map_pm == active_idx || in_cbt == 0)) {
                            U7StartMapGetForMember(cx0, cy0, map_pm);
                        } else if (U7IsInMapView(vx, vy)) {
                            U7StartMapActionWithWalk(0x326D /* 'm' Move */, cx0, cy0, 1, true, vx, vy);
                        }
                    } else if (start_zone == RuntimeState::U7Zone::EquipInvenSlot) {
                        if (U7IsInMapView(vx, vy)) {
                            if (U7IsOtherPartyMemberAtMapPixel(vx, vy)) {
                                /* Dragging an item from A's inventory onto companion B on the map -> Move (give)! */
                                int tx1 = ((vx >> 4) << 4) + 8;
                                int ty1 = ((vy >> 4) << 4) + 8;
                                U7StartAction(0x326D /* 'm' Move */, x0, y0, true, tx1, ty1);
                            } else {
                                U7StartDropFromInventory(x0, y0, vx, vy);
                            }
                        } else if (U7IsInRightPanel(vx, vy)) {
                            U7StartAction(0x326D /* 'm' Move */, x0, y0, true, vx, vy);
                        }
                    }
                } else {
                    if (g_rt.context_menu_enabled) {
                        /* Instant floating context menu next to cursor on object/NPC/item click */
                        if (!OpenContextMenuAt(x0, y0, sx, sy, start_zone)) {
                            if (start_zone == RuntimeState::U7Zone::Map) {
                                U7StartAction(0x266C /* 'l' Look */, x0, y0, false);
                            }
                        }
                    } else {
                        /* Classic U7 mode: arm 220ms Look timer (unless 2nd click arrives) */
                        g_rt.u7.pending_click_active = true;
                        g_rt.u7.pending_click_vx = x0;
                        g_rt.u7.pending_click_vy = y0;
                        g_rt.u7.pending_click_zone = start_zone;
                        g_rt.u7.pending_click_ms = U7NowMs();
                    }
                }
                return true;
            }
            return false;
        }
        return false;
    }

    /* ---- 2. Button DOWN: existing clickable overlays always get top priority ---- */
    if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
        /* Direct mouse click on SE / MD Title Screen Main Menu overlay */
        if (g_rt.is_launcher && g_rt.se_menu_visible) {
            if (sx >= g_rt.se_menu_x0 && sx < g_rt.se_menu_x1) {
                int mcnt = std::min(4, g_rt.se_menu_count);
                for (int i = 0; i < mcnt; ++i) {
                    if (sy >= g_rt.se_menu_ry0[i] && sy < g_rt.se_menu_ry1[i]) {
                        g_rt.se_menu_target = i;
                        g_rt.se_menu_last_sent_sel = -1;
                        g_rt.se_menu_step_cooldown = 0;
                        g_rt.se_menu_steps_left = 8;
                        return true;
                    }
                }
            }
            return false;
        }

        /* Mouse support during SE / MD Character Creation & Launcher dialogue */
        if (g_rt.is_launcher && !g_rt.launcher_captions.empty()) {
            for (const auto &btn : g_rt.launcher_click_btns) {
                if (sx >= btn.x0 && sx < btn.x1 && sy >= btn.y0 && sy < btn.y1) {
                    if (btn.bios_key != 0) BIOS_AddKeyToBuffer(btn.bios_key);
                    return true;
                }
            }
            if (g_rt.launcher_click_anywhere_continue) {
                BIOS_AddKeyToBuffer(0x3920); /* Space to advance dialogue */
                return true;
            }
            return true;
        }
        /* Click anywhere on SE / MD title splash, credits or cutscene transitions to advance */
        if (g_rt.is_launcher && !g_rt.se_menu_visible && g_rt.launcher_captions.empty()) {
            BIOS_AddKeyToBuffer(0x3920); /* Space */
            return true;
        }

        if (!g_rt.is_launcher && g_rt.win[2].active &&
            (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0 ||
             ReadCurrentClip().win_idx == 2)) {
            /* Window 2 scrollbar click */
            if (g_rt.win2_sb_max_scroll > 0 &&
                sx >= g_rt.win2_sb_x0 && sx < g_rt.win2_sb_x1 &&
                sy >= g_rt.win2_sb_y0 && sy < g_rt.win2_sb_y1) {
                int step = std::max(3, g_rt.win2_sb_avail_rows / 2);
                if (sy < g_rt.win2_sb_thumb_y0) {
                    WOU_ZH_OnMouseWheel(+step);
                } else if (sy >= g_rt.win2_sb_thumb_y1) {
                    WOU_ZH_OnMouseWheel(-step);
                } else if (sy >= g_rt.win2_sb_y1 - 12) {
                    g_rt.win[2].scroll_offset = 0;
                }
                return true;
            }

            /* Window 2 ASKC [Y 是]/[N 否], pause bar, red keywords & quick bar */
            bool in_talk_gets = WOU_ZH_IsInTalkInput();
            for (const auto &hs : g_rt.win2_hotspots) {
                if (sx >= hs.x0 && sx < hs.x1 && sy >= hs.y0 && sy < hs.y1) {
                    if (hs.topic_page_delta != 0) {
                        int tp = std::max(1, g_rt.topic_bar_total_pages);
                        g_rt.topic_bar_page = (g_rt.topic_bar_page + hs.topic_page_delta + tp) % tp;
                        return true;
                    }
                    if (hs.single_key_no_enter) {
                        g_rt.win[2].scroll_offset = 0;
                        g_rt.win2_waiting_pause = false;
                        if (!hs.en_keyword.empty()) {
                            unsigned char c = static_cast<unsigned char>(hs.en_keyword[0]);
                            if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
                            uint16_t key = (c == '\r') ? 0x1C0D : ((c == ' ') ? 0x3920 : uint16_t(c));
                            BIOS_AddKeyToBuffer(key);
                        }
                        return true;
                    }
                    if (!in_talk_gets) continue;
                    g_rt.win[2].scroll_offset = 0;
                    InjectKeywordToGuest(hs.en_keyword, hs.is_quick_bar ? "quick_bar" : "red_keyword");
                    return true;
                }
            }
            return false;
        }
    }

    /* ---- 3. Ultima VII-style gameplay mouse mode ---- */
    if (!U7IsGameplayMouseActive()) return false;

    /* Any new mouse click immediately interrupts an ongoing AutoWalk so player stays in control */
    if (g_rt.u7.act.stage == RuntimeState::U7ActStage::AutoWalk ||
        g_rt.u7.act.stage == RuntimeState::U7ActStage::SwitchToMember ||
        g_rt.u7.act.stage == RuntimeState::U7ActStage::WaitSwitchMember) {
        U7CancelAutoWalk();
    }

    int16_t mouse_mode = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
    int16_t pending_cmd = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)));
    int16_t status_disp = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay)));

    if (sdl_btn == 3 /* SDL_BUTTON_RIGHT */) {
        g_rt.u7.pending_click_active = false;
        /* If currently targeting a command (Attack/Move/Use/etc.), right-click cancels with Esc */
        if (mouse_mode != 0 || U7HasPendingCommand(pending_cmd) || g_rt.u7.act.stage != RuntimeState::U7ActStage::Idle) {
            if (g_rt.u7.act.walk_holding) {
                Mouse_ButtonReleased(0);
                g_rt.u7.act.walk_holding = false;
            }
            if (g_rt.u7.act.restore_party_after) {
                g_rt.u7.act.stage = RuntimeState::U7ActStage::RestorePartyMode;
                g_rt.u7.act.wait_frames = 2;
                g_rt.u7.act.timeout_frames = 8;
            } else {
                g_rt.u7.act = RuntimeState::U7Action{};
            }
            BIOS_AddKeyToBuffer(0x011B); /* Esc */
            g_rt.u7.rmb_cancel_swallow = true;
            return true;
        }
        /* In Map View when idle: right-click/hold walks natively via guest left button */
        if (U7IsInMapView(vx, vy)) {
            g_rt.u7.rmb_moving = true;
            /* Also turn active character toward cursor direction even if blocked on first tile */
            {
                int rdx = vx - 88, rdy = vy - 88;
                if (std::abs(rdx) > 6 || std::abs(rdy) > 6) {
                    int sx_d = (rdx > 6) ? 1 : ((rdx < -6) ? -1 : 0);
                    int sy_d = (rdy > 6) ? 1 : ((rdy < -6) ? -1 : 0);
                    static const int kDirFromDelta[3][3] = {
                        {7, 0, 1},
                        {6, -1, 2},
                        {5, 4, 3}
                    };
                    int d8 = kDirFromDelta[sy_d + 1][sx_d + 1];
                    if (d8 >= 0) TurnActiveActorToward(d8);
                }
            }
            U7MoveGuestCursor(vx, vy);
            Mouse_ButtonPressed(0);
            return true;
        }
        return false;
    }

    if (sdl_btn == 1 /* SDL_BUTTON_LEFT */) {
        /* When a command crosshair is active (e.g. manual Attack button), 0ms native click! */
        if (mouse_mode != 0 || U7HasPendingCommand(pending_cmd)) {
            g_rt.u7.pending_click_active = false;
            return false;
        }

        /* Determine if click is in a U7 interactive zone; UI buttons pass through immediately (0ms) */
        RuntimeState::U7Zone zone = RuntimeState::U7Zone::None;
        if (U7IsInMapView(vx, vy)) {
            zone = RuntimeState::U7Zone::Map;
        } else if (status_disp == 0x92 && U7IsInEquipOrInvenSlot(vx, vy)) {
            zone = RuntimeState::U7Zone::EquipInvenSlot;
        } else {
            g_rt.u7.pending_click_active = false;
            return false; /* UI button / party view / portrait / container back / HUD icon -> native! */
        }

        /* Check for double-click (<= 260ms, <= 6 virtual px, same zone) */
        int64_t now_ms = U7NowMs();
        if (g_rt.u7_dblclick_enabled &&
            g_rt.u7.pending_click_active &&
            g_rt.u7.pending_click_zone == zone &&
            (now_ms - g_rt.u7.pending_click_ms) <= 260 &&
            std::abs(vx - g_rt.u7.pending_click_vx) <= 6 &&
            std::abs(vy - g_rt.u7.pending_click_vy) <= 6) {
            g_rt.u7.pending_click_active = false;
            g_rt.u7.lmb_swallow_up = true;
            if (zone == RuntimeState::U7Zone::Map) {
                int cx0 = ((vx >> 4) << 4) + 8;
                int cy0 = ((vy >> 4) << 4) + 8;
                /* Smart double-click: friendly living NPC -> Talk ('t', reach 2);
                 * objects/doors/hostile -> Use ('u', reach 1, auto-walk if far; never auto-attack) */
                if (U7IsFriendlyLivingNpcAtMapPixel(vx, vy)) {
                    U7StartMapActionWithWalk(0x1474 /* 't' Talk */, cx0, cy0, 2, false);
                } else {
                    U7StartMapActionWithWalk(0x1675 /* 'u' Use */, cx0, cy0, 1, false);
                }
            } else {
                /* Equipment/Inventory slot double-click:
                 * Food / usable items (not container & not equippable) -> Use ('u');
                 * Weapons / armor / containers / equipped paperdoll slots -> native equip/unequip/open! */
                if (U7ShouldUseOnInvenDoubleClick(vx, vy)) {
                    U7StartAction(0x1675 /* 'u' Use */, vx, vy, false);
                } else {
                    U7StartAction(0 /* native left click */, vx, vy, false);
                }
            }
            return true;
        }

        /* Start potential single-click (Look) or drag (Move / Get / Drop) */
        g_rt.u7.pending_click_active = false;
        g_rt.u7.lmb_down = true;
        g_rt.u7.lmb_dragging = false;
        g_rt.u7.drag_start_vx = vx;
        g_rt.u7.drag_start_vy = vy;
        g_rt.u7.drag_cur_vx = vx;
        g_rt.u7.drag_cur_vy = vy;
        g_rt.u7.drag_start_zone = zone;
        return true;
    }

    return false;
}

bool WOU_ZH_OnKeyDown(int sdl_sym) {
    /* Never swallow modifier keys so DOSBox-X tracks Alt+Enter / Alt+Tab / Alt+F4 accurately */
    if ((sdl_sym >= 303 && sdl_sym <= 310) ||
        (sdl_sym >= 0x400000E0 && sdl_sym <= 0x400000E7)) {
        return false;
    }
    if (!g_rt.gamepad.in_dispatch) {
        g_rt.gamepad.mode_active = false;
        g_rt.gamepad.vcur_vis_frames = 0;
    }
    if (g_wou_zh_hooks_active && g_rt.is_launcher && g_rt.se_menu_target >= 0) {
        g_rt.se_menu_target = -1;
        g_rt.se_menu_last_sent_sel = -1;
        g_rt.se_menu_step_cooldown = 0;
        g_rt.se_menu_steps_left = 0;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.esc_menu.IsOpen()) {
        EscMenuOnKeyDown(sdl_sym);
        return true;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.party_modal.open) {
        auto &pm = g_rt.party_modal;
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1) psz = 1;
        if (psz > 8) psz = 8;
        if (sdl_sym == 27 /* Esc */ || sdl_sym == 'p' || sdl_sym == 'P') {
            ClosePartyStatusModal();
        } else if (sdl_sym == 273 || sdl_sym == 0x40000052 || sdl_sym == 'w' || sdl_sym == 'W' ||
                   sdl_sym == 276 || sdl_sym == 0x40000050 || sdl_sym == 'q' || sdl_sym == 'Q' || sdl_sym == '[') {
            pm.sel_member = (pm.sel_member + psz - 1) % psz;
        } else if (sdl_sym == 274 || sdl_sym == 0x40000051 ||
                   sdl_sym == 275 || sdl_sym == 0x4000004F || sdl_sym == 'r' || sdl_sym == 'R' || sdl_sym == ']') {
            pm.sel_member = (pm.sel_member + 1) % psz;
        } else if (sdl_sym >= '1' && sdl_sym <= '8') {
            int idx = sdl_sym - '1';
            if (idx < psz) pm.sel_member = idx;
        } else if (sdl_sym == 'c' || sdl_sym == 'C' || sdl_sym == 13 || sdl_sym == 32) {
            PartyStatusActivateAction(20201);
        } else if (sdl_sym == 's' || sdl_sym == 'S') {
            PartyStatusActivateAction(20202);
        } else if (sdl_sym == 'i' || sdl_sym == 'I' || sdl_sym == 'e' || sdl_sym == 'E') {
            PartyStatusActivateAction(20203);
        } else if (sdl_sym == 'h' || sdl_sym == 'H') {
            PartyStatusActivateAction(20204);
        }
        return true;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.trade_modal.open) {
        auto &tm = g_rt.trade_modal;
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1) psz = 1;
        if (psz > 8) psz = 8;
        bool is_eq_pane = (tm.equip_view && tm.focus_right);
        int mem_idx = (tm.focus_right && !tm.equip_view) ? tm.right_member : tm.left_member;
        if (mem_idx < 0 || mem_idx >= psz) mem_idx = 0;
        int16_t npc = int16_t(mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + mem_idx))));
        auto &stack = tm.focus_right ? tm.right_stack : tm.left_stack;
        int &sel = tm.focus_right ? tm.right_sel : tm.left_sel;
        int &sc = tm.focus_right ? tm.right_scroll : tm.left_scroll;
        std::vector<int16_t> cur_items;
        int vis_rows = 7;
        if (is_eq_pane) {
            cur_items = CollectEquippedItems(npc);
            vis_rows = 8;
        } else {
            PartyTradeValidateStack(stack, npc);
            bool in_c = !stack.empty();
            cur_items = CollectDirectChildren(in_c ? stack.back() : npc, !in_c);
            vis_rows = in_c ? 6 : 7;
        }
        int n_it = int(cur_items.size());
        if (n_it > 0) {
            if (sel < 0) sel = 0;
            if (sel >= n_it) sel = n_it - 1;
        } else {
            sel = 0;
        }
        auto sync_scroll = [&]() {
            if (sel < sc) sc = sel;
            if (sel >= sc + vis_rows) sc = sel - vis_rows + 1;
            if (sc < 0) sc = 0;
        };

        if (sdl_sym == 27 /* Esc */ || sdl_sym == 'i' || sdl_sym == 'I') {
            ClosePartyTradeModal();
        } else if (sdl_sym == 273 || sdl_sym == 0x40000052 || sdl_sym == 'w' || sdl_sym == 'W') {
            if (n_it > 0) { sel = (sel + n_it - 1) % n_it; sync_scroll(); }
        } else if (sdl_sym == 274 || sdl_sym == 0x40000051 || sdl_sym == 's' || sdl_sym == 'S') {
            if (n_it > 0) { sel = (sel + 1) % n_it; sync_scroll(); }
        } else if (sdl_sym == 276 || sdl_sym == 0x40000050 || sdl_sym == 'a' || sdl_sym == 'A') {
            tm.focus_right = false;
        } else if (sdl_sym == 275 || sdl_sym == 0x4000004F || sdl_sym == 'd' || sdl_sym == 'D') {
            tm.focus_right = true;
        } else if (sdl_sym == 'g' || sdl_sym == 'G') {
            PartyTradeActivateAction(5002);
        } else if (sdl_sym == 'p' || sdl_sym == 'P') {
            PartyTradeActivateAction(5003);
        } else if (sdl_sym == 9 /* Tab */) {
            PartyTradeActivateAction(5001); /* Swap Left <-> Right */
        } else if (sdl_sym == 8 /* Backspace */) {
            if (!is_eq_pane && !stack.empty()) {
                PartyTradeActivateAction(tm.focus_right ? 5401 : 5400);
            } else if (!tm.left_stack.empty()) {
                PartyTradeActivateAction(5400);
            } else if (!tm.right_stack.empty()) {
                PartyTradeActivateAction(5401);
            }
        } else if (sdl_sym == 'q' || sdl_sym == 'Q' || sdl_sym == '[') {
            if (psz >= 2) {
                int step_mem = (mem_idx + psz - 1) % psz;
                if (!tm.equip_view && step_mem == (tm.focus_right ? tm.left_member : tm.right_member) && psz > 2) {
                    step_mem = (step_mem + psz - 1) % psz;
                }
                PartyTradeActivateAction(((tm.focus_right && !tm.equip_view) ? 5200 : 5100) + step_mem);
            }
        } else if (sdl_sym == 'r' || sdl_sym == 'R' || sdl_sym == ']') {
            if (psz >= 2) {
                int step_mem = (mem_idx + 1) % psz;
                if (!tm.equip_view && step_mem == (tm.focus_right ? tm.left_member : tm.right_member) && psz > 2) {
                    step_mem = (step_mem + 1) % psz;
                }
                PartyTradeActivateAction(((tm.focus_right && !tm.equip_view) ? 5200 : 5100) + step_mem);
            }
        } else if (sdl_sym >= '1' && sdl_sym <= '8') {
            int idx = sdl_sym - '1';
            if (idx < psz) {
                PartyTradeActivateAction(((tm.focus_right && !tm.equip_view) ? 5200 : 5100) + idx);
            }
        } else if ((sdl_sym == 13 || sdl_sym == 32) && n_it > 0) {
            int16_t item = cur_items[size_t(sel)];
            if (is_eq_pane) {
                PartyTradeActivateAction(14000 + int(item)); /* Unequip */
            } else if (tm.equip_view) {
                PartyTradeActivateAction(16000 + int(item)); /* Smart Equip/Use/Open */
            } else {
                PartyTradeActivateAction((tm.focus_right ? 8000 : 6000) + int(item)); /* Transfer */
            }
        } else if ((sdl_sym == 'e' || sdl_sym == 'E' || sdl_sym == 'o' || sdl_sym == 'O') && n_it > 0) {
            int16_t item = cur_items[size_t(sel)];
            if (is_eq_pane) {
                U7StartInventoryItemAction(mem_idx, item, true, 8); /* Unequip */
            } else {
                uint16_t sh = mem_readw(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_ObjShapeType + item * 2)));
                uint16_t typ = sh & 0x3FFu;
                if (IsContainerObjType(typ)) {
                    PartyTradeOpenContainer(item, !tm.focus_right);
                } else if (!stack.empty()) {
                    PartyTradeShowToast("請先將此物品移至背包頂層再使用或裝備");
                } else if (IsUsableObjType(typ)) {
                    U7StartInventoryItemAction(mem_idx, item, false, 3);
                } else if (IsEquipableObjType(typ)) {
                    U7StartInventoryItemAction(mem_idx, item, false, 8);
                } else {
                    U7StartInventoryItemAction(mem_idx, item, false, 6);
                }
            }
        } else if ((sdl_sym == 'f' || sdl_sym == 'F' || sdl_sym == 'u' || sdl_sym == 'U' ||
                    sdl_sym == 'l' || sdl_sym == 'L' || sdl_sym == 'x' || sdl_sym == 'X') && n_it > 0) {
            int16_t item = cur_items[size_t(sel)];
            int cmd = (sdl_sym == 'f' || sdl_sym == 'F') ? 8
                    : ((sdl_sym == 'u' || sdl_sym == 'U') ? 3
                    : ((sdl_sym == 'l' || sdl_sym == 'L') ? 6 : 9));
            if (!is_eq_pane && !stack.empty()) {
                PartyTradeShowToast("請先將此物品移至背包頂層再執行此動作");
            } else {
                U7StartInventoryItemAction(mem_idx, item, is_eq_pane, cmd);
            }
        }
        return true;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.cont_modal.open) {
        auto &cm = g_rt.cont_modal;
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz < 1 || psz > 8) psz = 1;
        uint8_t rec_npc = mem_readb(PhysMake(g_rt.dgroup_seg, uint16_t(g_rt.prof.ds_Party + cm.recipient_member)));
        auto cur_items = cm.focus_right
                             ? CollectDirectChildren(int16_t(rec_npc), true)
                             : CollectDirectChildren(cm.container_obj, false);
        int n_it = int(cur_items.size());
        int &sel = cm.focus_right ? cm.right_sel : cm.left_sel;
        int &sc = cm.focus_right ? cm.right_scroll : cm.left_scroll;
        if (n_it > 0) {
            if (sel < 0) sel = 0;
            if (sel >= n_it) sel = n_it - 1;
        } else {
            sel = 0;
        }
        auto sync_scroll = [&]() {
            const int kVisRows = 7;
            if (sel < sc) sc = sel;
            if (sel >= sc + kVisRows) sc = sel - kVisRows + 1;
            if (sc < 0) sc = 0;
        };

        if (sdl_sym == 27 /* Esc */) {
            CloseContainerModal();
        } else if (sdl_sym == 'a' || sdl_sym == 'A') {
            ContainerModalActivateAction(950);
        } else if (sdl_sym == 273 || sdl_sym == 0x40000052 || sdl_sym == 'w' || sdl_sym == 'W') {
            if (n_it > 0) { sel = (sel + n_it - 1) % n_it; sync_scroll(); }
        } else if (sdl_sym == 274 || sdl_sym == 0x40000051 || sdl_sym == 's' || sdl_sym == 'S') {
            if (n_it > 0) { sel = (sel + 1) % n_it; sync_scroll(); }
        } else if (sdl_sym == 276 || sdl_sym == 0x40000050) {
            cm.focus_right = false;
        } else if (sdl_sym == 275 || sdl_sym == 0x4000004F || sdl_sym == 'd' || sdl_sym == 'D') {
            cm.focus_right = true;
        } else if (sdl_sym == 'q' || sdl_sym == 'Q' || sdl_sym == '[') {
            if (psz >= 2) ContainerModalActivateAction(910 + ((cm.recipient_member + psz - 1) % psz));
        } else if (sdl_sym == 'r' || sdl_sym == 'R' || sdl_sym == ']') {
            if (psz >= 2) ContainerModalActivateAction(910 + ((cm.recipient_member + 1) % psz));
        } else if (sdl_sym >= '1' && sdl_sym <= '8') {
            int idx = sdl_sym - '1';
            if (idx < psz) ContainerModalActivateAction(910 + idx);
        } else if ((sdl_sym == 13 || sdl_sym == 32 || sdl_sym == 'e' || sdl_sym == 'E') && n_it > 0) {
            int16_t item = cur_items[size_t(sel)];
            ContainerModalActivateAction((cm.focus_right ? 3000 : 1000) + int(item));
        }
        return true;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.ctx_menu.open) {
        auto &cm = g_rt.ctx_menu;
        int n = int(cm.items.size());
        if (sdl_sym == 27 /* Esc */) {
            cm.Close();
        } else if ((sdl_sym == 273 || sdl_sym == 0x40000052 || sdl_sym == 'w' || sdl_sym == 'W') && n > 0) {
            cm.sel_idx = (cm.sel_idx + n - 1) % n;
        } else if ((sdl_sym == 274 || sdl_sym == 0x40000051 || sdl_sym == 's' || sdl_sym == 'S') && n > 0) {
            cm.sel_idx = (cm.sel_idx + 1) % n;
        } else if ((sdl_sym == 13 || sdl_sym == 32 || sdl_sym == 'e' || sdl_sym == 'E') && cm.sel_idx >= 0 && cm.sel_idx < n) {
            ExecuteContextMenuAction(cm.items[size_t(cm.sel_idx)].cmd_id);
        } else if (sdl_sym >= '1' && sdl_sym <= '9' && (sdl_sym - '1') < n) {
            ExecuteContextMenuAction(cm.items[size_t(sdl_sym - '1')].cmd_id);
        } else {
            cm.Close();
        }
        return true;
    }
    if (g_wou_zh_hooks_active && !g_rt.is_launcher &&
        g_rt.u7.act.stage == RuntimeState::U7ActStage::AutoWalk) {
        U7CancelAutoWalk();
        if (sdl_sym == 27 /* SDLK_ESCAPE */) return true;
    }
    /* Tactical keyboard aiming shortcuts when SelectMode == 1 (Q/[/] cycle targets, E confirms) */
    if (g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.dgroup_seg != 0 &&
        g_rt.prof.ds_SelectMode != 0 && g_rt.u7.act.stage == RuntimeState::U7ActStage::Idle) {
        uint8_t sel_mode = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode));
        int16_t mouse_mode = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
        if (sel_mode == 1 && mouse_mode != 0) {
            if (sdl_sym == 'q' || sdl_sym == 'Q' || sdl_sym == ']' || sdl_sym == 281 || sdl_sym == 0x4000004E) {
                if (!CycleAimTarget(+1)) {
                    g_rt.hud_toast_msg = "射程內找不到其他可鎖定目標";
                    g_rt.hud_toast_frames = 75;
                }
                return true;
            }
            if (sdl_sym == '[' || sdl_sym == 280 || sdl_sym == 0x4000004B) {
                if (!CycleAimTarget(-1)) {
                    g_rt.hud_toast_msg = "射程內找不到其他可鎖定目標";
                    g_rt.hud_toast_frames = 75;
                }
                return true;
            }
            if (sdl_sym == 'e' || sdl_sym == 'E') {
                BIOS_AddKeyToBuffer(0x1C0D); /* Confirm aimed tile (Enter) */
                return true;
            }
        }
    }
    /* Cycle right-panel party member view with [ / ] when idle on map */
    if ((sdl_sym == '[' || sdl_sym == ']') && EscMenuCanOpen()) {
        int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
        if (psz >= 2) {
            if (psz > 8) psz = 8;
            int st_mem = int(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusMember))));
            if (st_mem < 0 || st_mem >= psz) st_mem = 0;
            int next_mem = (sdl_sym == ']') ? ((st_mem + 1) % psz) : ((st_mem + psz - 1) % psz);
            BIOS_AddKeyToBuffer(uint16_t(0x3B00 + next_mem * 0x100)); /* F1..F8 */
            return true;
        }
    }
    /* Turn-in-place when pressing directional movement keys (even if blocked by door/crate/NPC) */
    if (EscMenuCanOpen()) {
        int dir8 = SdlKeyToDir8(sdl_sym);
        if (dir8 >= 0) {
            TurnActiveActorToward(dir8);
            return false; /* Let DOS game process movement normally */
        }
    }
    auto is_mod_held = []() -> bool {
#ifdef _WIN32
        return ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) ||
               ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
#elif defined(C_SDL2)
        return (SDL_GetModState() & (KMOD_ALT | KMOD_CTRL | KMOD_GUI)) != 0;
#else
        return false;
#endif
    };
    /* Hotkey E: open Floating Context Menu on the tile directly in front of the active character */
    if ((sdl_sym == 'e' || sdl_sym == 'E') && g_rt.context_menu_enabled && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
                Mouse_ButtonReleased(0);
            }
            g_rt.u7.Reset();
            int16_t actor = GetActiveActorObj();
            int dir = ReadGuestActorFacingDir(actor);
            static const int kDirDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
            static const int kDirDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
            int front_vx = (5 + kDirDx[dir]) * 16 + 8;
            int front_vy = (5 + kDirDy[dir]) * 16 + 8;
            int anchor_sx = (front_vx * std::max(320, g_rt.last_out_w)) / 320;
            int anchor_sy = (front_vy * std::max(200, g_rt.last_out_h)) / 200;
            if (!OpenContextMenuAt(front_vx, front_vy, anchor_sx, anchor_sy, RuntimeState::U7Zone::Map)) {
                g_rt.hud_toast_msg = "正前方一格沒有可互動的物件或人物";
                g_rt.hud_toast_frames = 90;
            }
            return true;
        }
    }
    if (sdl_sym == 9 /* SDLK_TAB */ && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
                Mouse_ButtonReleased(0);
            }
            g_rt.u7.Reset();
            OpenAutomapOverlay();
            return true;
        }
    }
    if ((sdl_sym == 'p' || sdl_sym == 'P') && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
                Mouse_ButtonReleased(0);
            }
            g_rt.u7.Reset();
            OpenPartyStatusModal();
            return true;
        }
    }
    /* Hotkey H: Authentic 1-key Quick Heal (consumes SE bandage 0x86 / MD O2 bottle 0x144 for most wounded member) */
    if ((sdl_sym == 'h' || sdl_sym == 'H') && g_rt.quick_heal_enabled && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            ExecuteQuickHeal(-1, false);
            return true;
        }
    }
    if ((sdl_sym == 'o' || sdl_sym == 'O') && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            uint8_t sd = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_StatusDisplay));
            int psz = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PartySize)));
            if (psz < 1 || psz > 8) psz = 1;
            int active = int(mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_Active)));
            if (active < 0 || active >= psz) active = 0;
            /* Native 3-view top-right panel cycle (1 single BIOS key per press):
             * 0x91 Party -> (F1..F8) -> 0x92 Paperdoll/Inventory -> ('*') -> 0x90 Portrait/Stats -> ('/') -> 0x91 Party */
            if (sd == 0x91) {
                BIOS_AddKeyToBuffer(uint16_t(0x3B00 + active * 0x100)); /* F1..F8 */
                g_rt.hud_toast_msg = "右上區塊：裝備與背包視圖";
            } else if (sd == 0x92) {
                BIOS_AddKeyToBuffer(0x372A); /* '*' */
                g_rt.hud_toast_msg = "右上區塊：隊員個人屬性視圖";
            } else {
                BIOS_AddKeyToBuffer(0x352F); /* '/' */
                g_rt.hud_toast_msg = "右上區塊：全隊狀態總覽視圖";
            }
            g_rt.hud_toast_frames = 90;
            return true;
        }
    }
    if ((sdl_sym == 'i' || sdl_sym == 'I') && EscMenuCanOpen()) {
        if (!is_mod_held()) {
            if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
                Mouse_ButtonReleased(0);
            }
            g_rt.u7.Reset();
            OpenPartyTradeModal();
            return true;
        }
    }
    if ((sdl_sym == 'j' || sdl_sym == 'J') && EscMenuCanOpen()) {
        if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
            Mouse_ButtonReleased(0);
        }
        g_rt.u7.Reset();
        SaveJournal();
        g_rt.esc_menu.page = RuntimeState::EscMenuPage::Journal;
        g_rt.esc_menu.journal_line_scroll = 0;
        g_rt.esc_menu.toast_frames = 0;
        g_rt.esc_menu.toast_msg.clear();
        return true;
    }
    if (sdl_sym == 27 /* SDLK_ESCAPE */ && EscMenuCanOpen()) {
        if (g_rt.u7.rmb_moving || g_rt.u7.act.walk_holding) {
            Mouse_ButtonReleased(0);
        }
        g_rt.u7.Reset();
        g_rt.esc_menu.page = RuntimeState::EscMenuPage::Main;
        g_rt.esc_menu.sel_idx = 0;
        g_rt.esc_menu.toast_frames = 0;
        g_rt.esc_menu.toast_msg.clear();
        return true;
    }
    /* ---- Window 2 Dialogue Keyboard Navigation (Unified Bar, ASKC Y/N, Quantity Bar, Pause & Scroll) ---- */
    bool in_talk_gets = WOU_ZH_IsInTalkInput();
    bool in_win2_dialog = g_wou_zh_hooks_active && !g_rt.is_launcher && g_rt.dgroup_seg != 0 &&
                          g_rt.win[2].active &&
                          (in_talk_gets ||
                           mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0 ||
                           ReadCurrentClip().win_idx == 2);
    if (!in_win2_dialog) return false;

    auto activate_win2_nav = [&](int idx) -> bool {
        if (idx < 0 || idx >= int(g_rt.win2_nav_items.size())) return false;
        const auto hs = g_rt.win2_nav_items[size_t(idx)];
        g_rt.win[2].scroll_offset = 0;
        g_rt.win2_focus_idx = -1;
        if (hs.single_key_no_enter) {
            g_rt.win2_waiting_pause = false;
            if (!hs.en_keyword.empty()) {
                unsigned char c = static_cast<unsigned char>(hs.en_keyword[0]);
                if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
                uint16_t key = (c == '\r') ? 0x1C0D : ((c == ' ') ? 0x3920 : uint16_t(c));
                BIOS_AddKeyToBuffer(key);
            }
            return true;
        }
        if (!in_talk_gets) return false;
        InjectKeywordToGuest(hs.en_keyword, "kbd_focus");
        return true;
    };

    /* Dialogue history scroll hotkeys: PageUp / PageDown / Up / Down / End */
    if (sdl_sym == 280 || sdl_sym == 0x4000004B) { /* PageUp */
        return WOU_ZH_OnMouseWheel(6);
    }
    if (sdl_sym == 281 || sdl_sym == 0x4000004E) { /* PageDown */
        return WOU_ZH_OnMouseWheel(-6);
    }
    if (sdl_sym == 273 || sdl_sym == 0x40000052) { /* Up arrow -> scroll up 2 lines */
        return WOU_ZH_OnMouseWheel(2);
    }
    if (sdl_sym == 274 || sdl_sym == 0x40000051) { /* Down arrow -> scroll down 2 lines */
        return WOU_ZH_OnMouseWheel(-2);
    }
    if ((sdl_sym == 279 || sdl_sym == 0x4000004D) && g_rt.win[2].scroll_offset > 0) { /* End -> bottom */
        g_rt.win[2].scroll_offset = 0;
        return true;
    }

    /* Pause prompt ("請按任意鍵或點此繼續"): allow E / Enter / Space / Esc cleanly */
    if (!in_talk_gets && g_rt.win2_waiting_pause && g_rt.win2_focus_bar_kind == 5) {
        if (sdl_sym == 'e' || sdl_sym == 'E' || sdl_sym == 13 || sdl_sym == 32 || sdl_sym == 27) {
            g_rt.win2_waiting_pause = false;
            g_rt.win[2].scroll_offset = 0;
            BIOS_AddKeyToBuffer(0x3920); /* Space */
            return true;
        }
        return false;
    }

    /* Horizontal keyboard focus navigation across bottom bar chips (Topics / Y-N / Quantity) */
    if (!g_rt.win2_nav_items.empty()) {
        int n_nav = int(g_rt.win2_nav_items.size());
        bool is_left  = (sdl_sym == 276 || sdl_sym == 0x40000050);
        bool is_right = (sdl_sym == 275 || sdl_sym == 0x4000004F);
        if (is_left || is_right) {
            if (g_rt.win2_focus_idx < 0 || g_rt.win2_focus_idx >= n_nav) {
                g_rt.win2_focus_idx = is_right ? 0 : (n_nav - 1);
            } else if (is_right) {
                int last_topic_idx = (g_rt.win2_focus_bar_kind == 1 && g_rt.win2_focus_pin_bye) ? (n_nav - 2) : (n_nav - 1);
                if (g_rt.win2_focus_bar_kind == 1 && g_rt.topic_bar_total_pages > 1 &&
                    g_rt.win2_focus_idx == last_topic_idx && g_rt.topic_bar_page + 1 < g_rt.topic_bar_total_pages) {
                    g_rt.topic_bar_page++;
                    g_rt.win2_focus_idx = 0;
                } else {
                    g_rt.win2_focus_idx = (g_rt.win2_focus_idx + 1) % n_nav;
                }
            } else {
                if (g_rt.win2_focus_bar_kind == 1 && g_rt.topic_bar_total_pages > 1 &&
                    g_rt.win2_focus_idx == 0 && g_rt.topic_bar_page > 0) {
                    g_rt.topic_bar_page--;
                    g_rt.win2_focus_idx = 0;
                } else {
                    g_rt.win2_focus_idx = (g_rt.win2_focus_idx + n_nav - 1) % n_nav;
                }
            }
            return true;
        }
        /* Tab cycles topic pages in Unified Bar */
        if (sdl_sym == 9 /* Tab */ && g_rt.win2_focus_bar_kind == 1 && g_rt.topic_bar_total_pages > 1) {
            g_rt.topic_bar_page = (g_rt.topic_bar_page + 1) % g_rt.topic_bar_total_pages;
            g_rt.win2_focus_idx = 0;
            return true;
        }
        /* Enter (or Space/E when not typing in CON_gets) activates focused bottom bar chip */
        bool empty_typing = g_rt.win[2].input_echo.empty() && g_rt.win[2].ime_buffer.empty();
        bool confirm_key = (sdl_sym == 13 /* Enter */) ||
                           (!in_talk_gets && (sdl_sym == 32 /* Space */ || sdl_sym == 'e' || sdl_sym == 'E'));
        if (confirm_key && g_rt.win2_focus_idx >= 0 && g_rt.win2_focus_idx < n_nav && (!in_talk_gets || empty_typing)) {
            return activate_win2_nav(g_rt.win2_focus_idx);
        }
        /* Esc quick cancel / bye when no IME/typed text is pending */
        if (sdl_sym == 27 /* Esc */ && empty_typing) {
            if (g_rt.win2_focus_bar_kind == 1 && g_rt.win2_focus_pin_bye) {
                InjectKeywordToGuest("bye", "kbd_esc_bye");
                g_rt.win2_focus_idx = -1;
                return true;
            }
            if (g_rt.win2_focus_bar_kind == 2) { /* OP_GETINT cancel -> 0 */
                InjectKeywordToGuest("0", "kbd_esc_cancel_qty");
                g_rt.win2_focus_idx = -1;
                return true;
            }
            if (g_rt.win2_focus_bar_kind == 3) { /* OP_GETDIGIT cancel -> '0' */
                g_rt.win2_focus_idx = -1;
                BIOS_AddKeyToBuffer(uint16_t('0'));
                return true;
            }
            if (g_rt.win2_focus_bar_kind == 4) { /* ASKC Y/N cancel -> 'N' if available */
                for (int i = 0; i < n_nav; ++i) {
                    if (g_rt.win2_nav_items[size_t(i)].en_keyword == "n" ||
                        g_rt.win2_nav_items[size_t(i)].en_keyword == "N") {
                        return activate_win2_nav(i);
                    }
                }
            }
        }
    }

    if (!in_talk_gets) return false;

    /* Quick-Keyword Bar hotkeys: F5=name, F6=job, F7=bye, F8=yes, F9=no (SDL1 286..290 & SDL2 0x4000003E..42) */
    static const char *kQuickKws[5] = {"name", "job", "bye", "yes", "no"};
    int fidx = -1;
    if (sdl_sym >= 286 && sdl_sym <= 290) fidx = sdl_sym - 286;
    else if (sdl_sym >= 0x4000003E && sdl_sym <= 0x40000042) fidx = sdl_sym - 0x4000003E;
    if (fidx >= 0 && fidx < 5) {
        InjectKeywordToGuest(kQuickKws[fidx], "hotkey_F" + std::to_string(5 + fidx));
        return true;
    }

    /* Active Chinese IME buffer editing (Backspace / Escape / Enter) */
    if (!g_rt.win[2].ime_buffer.empty()) {
        if (sdl_sym == 8 /* SDLK_BACKSPACE */) {
            PopBackUtf8Char(g_rt.win[2].ime_buffer);
            g_rt.win[2].ime_hint.clear();
            return true;
        }
        if (sdl_sym == 27 /* SDLK_ESCAPE */) {
            g_rt.win[2].ime_buffer.clear();
            g_rt.win[2].ime_hint.clear();
            return true;
        }
        if (sdl_sym == 13 /* SDLK_RETURN */) {
            std::string en_kw;
            std::string zh_q = g_rt.win[2].ime_buffer;
            if (g_rt.aliases.Resolve(zh_q, en_kw)) {
                InjectKeywordToGuest(en_kw, "ime:" + zh_q);
            } else {
                g_rt.Log("IME_UNMAPPED: " + zh_q);
                g_rt.win[2].ime_buffer.clear();
                g_rt.win[2].ime_hint = "(無此詞別名，請點紅字)";
            }
            return true;
        }
    } else if (!g_rt.win[2].ime_hint.empty()) {
        g_rt.win[2].ime_hint.clear();
    }

    return false;
}

bool WOU_ZH_OnImeUtf16(const uint16_t *utf16, int len) {
    if (g_wou_zh_hooks_active && g_rt.esc_menu.IsOpen()) return true;
    if (!WOU_ZH_IsInTalkInput() || !utf16 || len <= 0) return false;
    std::string utf8;
    bool has_non_ascii = false;
    for (int i = 0; i < len; ++i) {
        uint32_t cp = utf16[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < len) {
            uint32_t lo = utf16[i + 1];
            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                ++i;
            }
        }
        if (cp >= 0x80u) has_non_ascii = true;
        if (cp >= 0x20u) AppendUtf8Codepoint(utf8, cp);
    }
    if (!has_non_ascii) return false;
    g_rt.win[2].ime_hint.clear();
    if (g_rt.win[2].ime_buffer.size() + utf8.size() <= 48) {
        g_rt.win[2].ime_buffer += utf8;
    }
    return true;
}

bool WOU_ZH_OnImeUtf8(const char *utf8) {
    if (g_wou_zh_hooks_active && g_rt.esc_menu.IsOpen()) return true;
    if (!WOU_ZH_IsInTalkInput() || !utf8 || !utf8[0]) return false;
    std::string s(utf8);
    bool has_non_ascii = false;
    for (unsigned char c : s) {
        if (c >= 0x80u) { has_non_ascii = true; break; }
    }
    if (!has_non_ascii) return false;
    std::vector<uint32_t> cps;
    if (!DecodeUtf8Strict(s, cps)) return false;
    g_rt.win[2].ime_hint.clear();
    if (g_rt.win[2].ime_buffer.size() + s.size() <= 48) {
        g_rt.win[2].ime_buffer += s;
    }
    return true;
}

/* ============================================================================
 * 11. Native Windows XInput Controller Support + Right-Stick Virtual Cursor
 * ============================================================================ */

namespace {

#ifdef _WIN32
struct WouXInputGamepad {
    uint16_t wButtons;
    uint8_t bLeftTrigger;
    uint8_t bRightTrigger;
    int16_t sThumbLX;
    int16_t sThumbLY;
    int16_t sThumbRX;
    int16_t sThumbRY;
};
struct WouXInputState {
    uint32_t dwPacketNumber;
    WouXInputGamepad Gamepad;
};
typedef uint32_t (WINAPI *PFN_WouXInputGetState)(uint32_t dwUserIndex, WouXInputState *pState);

PFN_WouXInputGetState ResolveXInputGetState() {
    static bool s_tried = false;
    static PFN_WouXInputGetState s_fn = nullptr;
    if (!s_tried) {
        s_tried = true;
        static const char *kDlls[3] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
        for (const char *name : kDlls) {
            HMODULE hm = LoadLibraryA(name);
            if (hm) {
                s_fn = reinterpret_cast<PFN_WouXInputGetState>(GetProcAddress(hm, "XInputGetState"));
                if (s_fn) break;
            }
        }
    }
    return s_fn;
}
#endif

void GamepadDispatchKey(int sdl_sym) {
    g_rt.gamepad.in_dispatch = true;
    WOU_ZH_OnKeyDown(sdl_sym);
    g_rt.gamepad.in_dispatch = false;
}

void GamepadDispatchWheel(int delta) {
    g_rt.gamepad.in_dispatch = true;
    WOU_ZH_OnMouseWheel(delta);
    g_rt.gamepad.in_dispatch = false;
}

void GamepadDispatchVirtualClick() {
    int ow = std::max(320, g_rt.last_out_w);
    int oh = std::max(200, g_rt.last_out_h);
    int sx = std::max(0, std::min(ow - 1, g_rt.mouse_surf_x));
    int sy = std::max(0, std::min(oh - 1, g_rt.mouse_surf_y));
    int vx = std::max(0, std::min(319, (sx * 320) / ow));
    int vy = std::max(0, std::min(199, (sy * 200) / oh));
    g_rt.gamepad.in_dispatch = true;
    U7MoveGuestCursor(vx, vy);
    bool handled = WOU_ZH_OnMouseButton(1, true, sx, sy, ow, oh);
    if (handled) {
        WOU_ZH_OnMouseButton(1, false, sx, sy, ow, oh);
    } else {
        Mouse_ButtonPressed(0);
        Mouse_ButtonReleased(0);
    }
    g_rt.gamepad.in_dispatch = false;
}

/* Inspect last 2 lines of Window 3 (Message Log) to classify native DOS prompts
 * (Rest Y/N, Rest hours 1-9, Guard selection, MD gun setting R/S/C) for gamepad hints. */
int DetectNativeDosPromptKind() {
    if (!g_rt.win[3].active || g_rt.win[3].lines.empty()) return 0;
    std::string tail;
    size_t n = g_rt.win[3].lines.size();
    size_t start = (n >= 2) ? (n - 2) : 0;
    for (size_t i = start; i < n; ++i) {
        for (const auto &sc : g_rt.win[3].lines[i].chars) {
            AppendUtf8Codepoint(tail, sc.cp);
        }
        tail.push_back(' ');
    }
    auto has = [&](const char *sub) -> bool { return tail.find(sub) != std::string::npos; };
    if (has("How many hours") || has("幾小時") || has("幾個小時") || has("多久")) return 2;
    if (has("Who will guard") || has("守夜") || has("警戒") || has("站崗")) return 3;
    if (has("New setting") || has("Shotgun") || has("Combination") || has("射擊模式") || has("新設定")) return 4;
    if (has("sunrise") || has("sunset") || has("Rest until") || has("休息至") || has("日出") || has("日落") ||
        has("(Y/N)") || has("是否")) return 1;
    return 5;
}

void WOU_ZH_TickGamepad() {
#if defined(_WIN32) || defined(C_SDL2)
    if (!g_rt.gamepad_enabled) {
        g_rt.gamepad.mode_active = false;
        g_rt.gamepad.vcur_vis_frames = 0;
        return;
    }
    auto &gp = g_rt.gamepad;
    if (gp.vcur_vis_frames > 0) gp.vcur_vis_frames--;

    int64_t now_ms = U7NowMs();
    if (now_ms - gp.last_poll_ms < 15) return;
    double dt_sec = std::min(0.05, std::max(0.008, double(now_ms - gp.last_poll_ms) / 1000.0));
    gp.last_poll_ms = now_ms;

    /* Normalized controller state shared by Windows XInput & macOS/Linux SDL2 GameController */
    constexpr uint16_t kUp    = 0x0001;
    constexpr uint16_t kDown  = 0x0002;
    constexpr uint16_t kLeft  = 0x0004;
    constexpr uint16_t kRight = 0x0008;
    constexpr uint16_t kStart = 0x0010;
    constexpr uint16_t kBack  = 0x0020;
    constexpr uint16_t kL3    = 0x0040;
    constexpr uint16_t kR3    = 0x0080;
    constexpr uint16_t kLB    = 0x0100;
    constexpr uint16_t kRB    = 0x0200;
    constexpr uint16_t kA     = 0x1000;
    constexpr uint16_t kB     = 0x2000;
    constexpr uint16_t kX     = 0x4000;
    constexpr uint16_t kY     = 0x8000;

    auto norm_axis = [](int16_t v) -> double {
        return (v < 0) ? (double(v) / 32768.0) : (double(v) / 32767.0);
    };

    uint16_t btns = 0;
    bool lt = false, rt = false;
    double lx = 0.0, ly = 0.0, rx = 0.0, ry = 0.0;
    bool found = false;

#ifdef _WIN32
    PFN_WouXInputGetState pGetState = ResolveXInputGetState();
    if (!pGetState) return;

    /* Only accept gamepad input when DOSBox-X window is foreground */
    HWND fg = GetForegroundWindow();
    DWORD fg_pid = 0;
    if (!fg || (GetWindowThreadProcessId(fg, &fg_pid), fg_pid != GetCurrentProcessId())) {
        gp.prev_buttons = 0;
        gp.prev_lt = false;
        gp.prev_rt = false;
        gp.prev_dir8 = -1;
        gp.prev_nav_dir = -1;
        return;
    }

    WouXInputState st{};
    if (gp.active_slot >= 0 && gp.active_slot < 4 && pGetState(uint32_t(gp.active_slot), &st) == 0) {
        found = true;
    } else {
        for (int s = 0; s < 4; ++s) {
            if (pGetState(uint32_t(s), &st) == 0) {
                gp.active_slot = s;
                found = true;
                break;
            }
        }
    }
    if (found) {
        btns = st.Gamepad.wButtons;
        lt = (st.Gamepad.bLeftTrigger > 90);
        rt = (st.Gamepad.bRightTrigger > 90);
        lx = norm_axis(st.Gamepad.sThumbLX);
        ly = norm_axis(st.Gamepad.sThumbLY);
        rx = norm_axis(st.Gamepad.sThumbRX);
        ry = norm_axis(st.Gamepad.sThumbRY);
    }
#elif defined(C_SDL2)
    static bool s_gc_inited = false;
    static SDL_GameController *s_gc = nullptr;
    if (!s_gc_inited) {
        s_gc_inited = true;
        if ((SDL_WasInit(SDL_INIT_GAMECONTROLLER) & SDL_INIT_GAMECONTROLLER) == 0) {
            SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
        }
    }
    if (s_gc && !SDL_GameControllerGetAttached(s_gc)) {
        SDL_GameControllerClose(s_gc);
        s_gc = nullptr;
    }
    if (!s_gc) {
        int nj = SDL_NumJoysticks();
        for (int j = 0; j < nj; ++j) {
            if (SDL_IsGameController(j)) {
                s_gc = SDL_GameControllerOpen(j);
                if (s_gc) { gp.active_slot = j; break; }
            }
        }
    }
    if (s_gc) {
        found = true;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_DPAD_UP))       btns |= kUp;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN))     btns |= kDown;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT))     btns |= kLeft;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))    btns |= kRight;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_START))         btns |= kStart;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_BACK))          btns |= kBack;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_LEFTSTICK))     btns |= kL3;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK))    btns |= kR3;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  btns |= kLB;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) btns |= kRB;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_A))             btns |= kA;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_B))             btns |= kB;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_X))             btns |= kX;
        if (SDL_GameControllerGetButton(s_gc, SDL_CONTROLLER_BUTTON_Y))             btns |= kY;
        lt = (SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 10000);
        rt = (SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 10000);
        lx =  norm_axis(SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_LEFTX));
        ly = -norm_axis(SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_LEFTY)); /* SDL2 -Y is Up -> +Y is Up */
        rx =  norm_axis(SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_RIGHTX));
        ry = -norm_axis(SDL_GameControllerGetAxis(s_gc, SDL_CONTROLLER_AXIS_RIGHTY));
    }
#endif

    gp.connected = found;
    if (!found) {
        gp.active_slot = -1;
        gp.prev_buttons = 0;
        gp.prev_lt = false;
        gp.prev_rt = false;
        gp.prev_dir8 = -1;
        gp.prev_nav_dir = -1;
        return;
    }

    const uint16_t pressed = uint16_t(btns & ~gp.prev_buttons);
    const bool lt_pressed = (lt && !gp.prev_lt);
    const bool rt_pressed = (rt && !gp.prev_rt);
    gp.prev_buttons = btns;
    gp.prev_lt = lt;
    gp.prev_rt = rt;
    const double lmag = std::hypot(lx, ly);
    const double rmag = std::hypot(rx, ry);

    /* Activate gamepad HUD mode on any deliberate button/stick input */
    if (pressed != 0 || lt_pressed || rt_pressed || lmag > 0.32 || rmag > 0.25) {
        gp.mode_active = true;
    }

    /* Compute 8-way movement direction (D-Pad supports diagonals; Left Stick uses 8 clean 45° sectors) */
    int dir8 = -1;
    {
        int dx = ((btns & kRight) ? 1 : 0) - ((btns & kLeft) ? 1 : 0);
        int dy = ((btns & kDown)  ? 1 : 0) - ((btns & kUp)   ? 1 : 0);
        if (dx != 0 || dy != 0) {
            static const int kD8[3][3] = {
                {7, 0, 1},
                {6, -1, 2},
                {5, 4, 3}
            };
            dir8 = kD8[dy + 1][dx + 1];
        } else if (lmag > 0.30) {
            constexpr double kPi = 3.14159265358979323846;
            int sec = int(std::floor((std::atan2(lx, ly) + kPi / 8.0) / (kPi / 4.0)));
            dir8 = ((sec % 8) + 8) % 8;
        }
    }

    /* Compute 4-way UI navigation direction (0=Up, 1=Right, 2=Down, 3=Left) */
    int nav_dir = -1;
    if (btns & kUp) nav_dir = 0;
    else if (btns & kDown) nav_dir = 2;
    else if (btns & kLeft) nav_dir = 3;
    else if (btns & kRight) nav_dir = 1;
    else if (lmag > 0.36) {
        if (std::abs(ly) >= std::abs(lx)) nav_dir = (ly > 0.0) ? 0 : 2;
        else nav_dir = (lx > 0.0) ? 1 : 3;
    }

    auto poll_nav_step = [&]() -> int {
        if (nav_dir < 0) {
            gp.prev_nav_dir = -1;
            return -1;
        }
        if (nav_dir != gp.prev_nav_dir) {
            gp.prev_nav_dir = nav_dir;
            gp.nav_repeat_ms = now_ms + 230;
            return nav_dir;
        }
        if (now_ms >= gp.nav_repeat_ms) {
            gp.nav_repeat_ms = now_ms + 115;
            return nav_dir;
        }
        return -1;
    };

    auto poll_dir8_step = [&]() -> int {
        if (dir8 < 0) {
            gp.prev_dir8 = -1;
            return -1;
        }
        if (dir8 != gp.prev_dir8) {
            gp.prev_dir8 = dir8;
            gp.dir_repeat_ms = now_ms + 185;
            return dir8;
        }
        if (now_ms >= gp.dir_repeat_ms) {
            gp.dir_repeat_ms = now_ms + 105;
            return dir8;
        }
        return -1;
    };

    static const int kNavSdlSym[4] = {273 /* Up */, 275 /* Right */, 274 /* Down */, 276 /* Left */};
    static const uint16_t kDir8Bios[8] = {
        0x4800 /* N */,  0x4900 /* NE */, 0x4D00 /* E */,  0x5100 /* SE */,
        0x5000 /* S */,  0x4F00 /* SW */, 0x4B00 /* W */,  0x4700 /* NW */
    };

    /* Universal Right-Stick Virtual Mouse Cursor helper */
    auto update_virtual_cursor = [&]() {
        if (rmag > 0.22) {
            int ow = std::max(320, g_rt.last_out_w);
            int oh = std::max(200, g_rt.last_out_h);
            if (gp.vcur_vis_frames <= 0 && g_rt.mouse_surf_x >= 0 && g_rt.mouse_surf_y >= 0) {
                gp.vcur_fx = double(g_rt.mouse_surf_x);
                gp.vcur_fy = double(g_rt.mouse_surf_y);
            }
            double mag_adj = (rmag - 0.22) / 0.78;
            double speed = (double(ow) * 0.65) * (0.25 + 0.75 * mag_adj * mag_adj);
            gp.vcur_fx += (rx / rmag) * speed * dt_sec;
            gp.vcur_fy -= (ry / rmag) * speed * dt_sec; /* XInput +Y is Up */
            gp.vcur_fx = std::max(0.0, std::min(double(ow - 1), gp.vcur_fx));
            gp.vcur_fy = std::max(0.0, std::min(double(oh - 1), gp.vcur_fy));
            int sx = int(gp.vcur_fx);
            int sy = int(gp.vcur_fy);
            int vx = std::max(0, std::min(319, (sx * 320) / ow));
            int vy = std::max(0, std::min(199, (sy * 200) / oh));
            gp.vcur_vis_frames = 180;
            gp.in_dispatch = true;
            WOU_ZH_OnMouseMove(sx, sy, ow, oh);
            U7MoveGuestCursor(vx, vy);
            gp.in_dispatch = false;
        }
    };

    /* ---- State 0: Launcher / Title Screen / Character Creation ---- */
    if (g_rt.is_launcher) {
        update_virtual_cursor();
        if (pressed & kR3) GamepadDispatchVirtualClick();
        int step = poll_nav_step();
        if (step == 0) BIOS_AddKeyToBuffer(0x4800); /* Up */
        else if (step == 2) BIOS_AddKeyToBuffer(0x5000); /* Down */
        else if (step == 3) BIOS_AddKeyToBuffer(0x4B00); /* Left */
        else if (step == 1) BIOS_AddKeyToBuffer(0x4D00); /* Right */
        if (pressed & kA) {
            BIOS_AddKeyToBuffer(g_rt.launcher_click_anywhere_continue ? 0x3920 : 0x1C0D);
        } else if (pressed & kStart) {
            BIOS_AddKeyToBuffer(0x1C0D);
        } else if (pressed & kB) {
            BIOS_AddKeyToBuffer(0x011B);
        } else if (pressed & kX) {
            BIOS_AddKeyToBuffer(0x1E61); /* 'a' */
        } else if (pressed & kY) {
            BIOS_AddKeyToBuffer(0x3062); /* 'b' */
        } else if (pressed & kRB) {
            BIOS_AddKeyToBuffer(0x2E63); /* 'c' (for 3-choice character creation) */
        } else if (pressed & kLB) {
            /* Quick default name entry ("Avatar" + Enter) for zero-keyboard character creation */
            static const uint16_t kAvatarKeys[7] = {
                0x1E41 /* A */, 0x2F76 /* v */, 0x1E61 /* a */, 0x1474 /* t */,
                0x1E61 /* a */, 0x1372 /* r */, 0x1C0D /* Enter */
            };
            for (uint16_t k : kAvatarKeys) BIOS_AddKeyToBuffer(k);
        }
        return;
    }

    if (g_rt.dgroup_seg == 0) return;

    /* ---- State 1: Integrated Esc System Menu (Main, Save/Load, Journal, Automap, Controls, Settings) ---- */
    if (g_rt.esc_menu.IsOpen()) {
        auto &em = g_rt.esc_menu;
        if (em.page == RuntimeState::EscMenuPage::Automap) {
            if (rmag > 0.35 && now_ms >= gp.rscroll_ms) {
                gp.rscroll_ms = now_ms + 70;
                if (std::abs(ry) >= std::abs(rx)) GamepadDispatchKey((ry > 0.0) ? 273 : 274);
                else GamepadDispatchKey((rx > 0.0) ? 275 : 276);
            }
            if (pressed & kLB) GamepadDispatchKey('-');
            if (pressed & kRB) GamepadDispatchKey('=');
            if (pressed & kX) GamepadDispatchKey('f');
            if (pressed & (kY | kA)) GamepadDispatchKey('c');
            if (lt_pressed) GamepadDispatchKey('[');
            if (rt_pressed) GamepadDispatchKey(']');
            if (pressed & kBack) { EscMenuCloseToGame(); return; }
        } else if (em.page == RuntimeState::EscMenuPage::Journal) {
            if (std::abs(ry) > 0.35 && now_ms >= gp.rscroll_ms) {
                gp.rscroll_ms = now_ms + 85;
                GamepadDispatchWheel((ry > 0.0) ? +3 : -3);
            }
            if (lt_pressed) GamepadDispatchKey(280); /* PgUp: scroll dialogue / clues up */
            if (rt_pressed) GamepadDispatchKey(281); /* PgDn: scroll dialogue / clues down */
            if (pressed & kLB) GamepadDispatchKey(276);
            if (pressed & kRB) GamepadDispatchKey(275);
        } else if (em.page == RuntimeState::EscMenuPage::Controls) {
            if (pressed & kLB) GamepadDispatchKey(276);
            if (pressed & kRB) GamepadDispatchKey(275);
        } else {
            update_virtual_cursor();
            if (pressed & kR3) GamepadDispatchVirtualClick();
        }
        int step = poll_nav_step();
        if (step >= 0) GamepadDispatchKey(kNavSdlSym[step]);
        if (pressed & kA) GamepadDispatchKey(13);
        if (pressed & kB) GamepadDispatchKey(27);
        if (pressed & kStart) EscMenuCloseToGame();
        return;
    }

    /* ---- State 2: Party Status & Character Attributes Modal (P) ---- */
    if (g_rt.party_modal.open) {
        update_virtual_cursor();
        if (pressed & kR3) GamepadDispatchVirtualClick();
        int step = poll_nav_step();
        if (step == 0 || step == 3) GamepadDispatchKey(273);
        else if (step == 2 || step == 1) GamepadDispatchKey(274);
        if (pressed & kLB) GamepadDispatchKey(273);
        if (pressed & kRB) GamepadDispatchKey(274);
        if (pressed & kA) GamepadDispatchKey('c');
        if (pressed & kX) GamepadDispatchKey('s');
        if (pressed & kY) GamepadDispatchKey('i');
        if (rt_pressed) GamepadDispatchKey('h'); /* Quick Heal */
        if (pressed & (kB | kStart)) GamepadDispatchKey(27);
        return;
    }

    /* ---- State 3: Backpack / Equipment / Party Trade Modal (I) ---- */
    if (g_rt.trade_modal.open) {
        update_virtual_cursor();
        if (pressed & kR3) GamepadDispatchVirtualClick();
        int step = poll_nav_step();
        if (step >= 0) GamepadDispatchKey(kNavSdlSym[step]);
        if (pressed & kA) GamepadDispatchKey(13);
        if (pressed & kX) GamepadDispatchKey('e');
        if (pressed & kY) GamepadDispatchKey('g');
        if (pressed & kLB) GamepadDispatchKey('q');
        if (pressed & kRB) GamepadDispatchKey('r');
        if (lt_pressed) GamepadDispatchKey('l');
        if (rt_pressed) GamepadDispatchKey('f');
        if (pressed & kL3) GamepadDispatchKey(9); /* Tab: Swap Left <-> Right */
        if (pressed & kBack) GamepadDispatchKey('p'); /* Jump to Party Status */
        if (pressed & kB) {
            auto &tm = g_rt.trade_modal;
            bool in_nested = (!tm.equip_view && tm.focus_right) ? !tm.right_stack.empty()
                                                                : (!tm.focus_right && !tm.left_stack.empty());
            GamepadDispatchKey(in_nested ? 8 /* Backspace: Up Level */ : 27 /* Esc: Close */);
        }
        if (pressed & kStart) GamepadDispatchKey(27);
        return;
    }

    /* ---- State 4: Container Loot & Stash Modal ---- */
    if (g_rt.cont_modal.open) {
        update_virtual_cursor();
        if (pressed & kR3) GamepadDispatchVirtualClick();
        int step = poll_nav_step();
        if (step >= 0) GamepadDispatchKey(kNavSdlSym[step]);
        if (pressed & kA) GamepadDispatchKey(13);
        if (pressed & kY) GamepadDispatchKey('a'); /* Take All */
        if (pressed & kLB) GamepadDispatchKey('q');
        if (pressed & kRB) GamepadDispatchKey('r');
        if (pressed & (kB | kStart)) GamepadDispatchKey(27);
        return;
    }

    /* ---- State 5: Floating Context Menu ---- */
    if (g_rt.ctx_menu.open) {
        int step = poll_nav_step();
        if (step == 0) GamepadDispatchKey(273);
        else if (step == 2) GamepadDispatchKey(274);
        if (pressed & kA) GamepadDispatchKey(13);
        if (pressed & (kB | kStart)) GamepadDispatchKey(27);
        return;
    }

    /* ---- State 6: Window 2 Dialogue (Topics, ASKC Y/N, Quantity Bar, Pause, History Scroll) ---- */
    bool in_talk_gets = WOU_ZH_IsInTalkInput();
    bool in_win2_dialog = g_rt.win[2].active &&
                          (in_talk_gets ||
                           mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0 ||
                           ReadCurrentClip().win_idx == 2);
    if (in_win2_dialog) {
        if (std::abs(ry) > 0.35 && now_ms >= gp.rscroll_ms) {
            gp.rscroll_ms = now_ms + 80;
            GamepadDispatchWheel((ry > 0.0) ? +2 : -2);
        }
        int step = poll_nav_step();
        if (step == 1) GamepadDispatchKey(275); /* Right */
        else if (step == 3) GamepadDispatchKey(276); /* Left */
        else if (step == 0) GamepadDispatchWheel(+2); /* Up scrolls history */
        else if (step == 2) GamepadDispatchWheel(-2); /* Down scrolls history */

        if (pressed & kLB) {
            if (g_rt.win2_focus_bar_kind == 1 && g_rt.topic_bar_total_pages > 1) {
                g_rt.topic_bar_page = (g_rt.topic_bar_page + g_rt.topic_bar_total_pages - 1) % g_rt.topic_bar_total_pages;
                g_rt.win2_focus_idx = 0;
            }
        }
        if (pressed & kRB) {
            if (g_rt.win2_focus_bar_kind == 1 && g_rt.topic_bar_total_pages > 1) {
                g_rt.topic_bar_page = (g_rt.topic_bar_page + 1) % g_rt.topic_bar_total_pages;
                g_rt.win2_focus_idx = 0;
            }
        }
        if (pressed & kA) {
            if (!in_talk_gets && g_rt.win2_waiting_pause) {
                GamepadDispatchKey(32);
            } else if (g_rt.win2_focus_idx < 0 && !g_rt.win2_nav_items.empty()) {
                g_rt.win2_focus_idx = 0;
                GamepadDispatchKey(13);
            } else {
                GamepadDispatchKey(13);
            }
        }
        if (pressed & kB) {
            GamepadDispatchKey(27);
        }
        return;
    }

    /* ---- State 7: Ranged Aiming / Target Selection (SelectMode == 1, MouseMode != 0) ---- */
    if (g_rt.prof.ds_SelectMode != 0 && g_rt.u7.act.stage == RuntimeState::U7ActStage::Idle) {
        uint8_t sel_mode = mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode));
        int16_t mouse_mode = int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)));
        if (sel_mode == 1 && mouse_mode != 0) {
            int dstep = poll_dir8_step();
            if (dstep >= 0) BIOS_AddKeyToBuffer(kDir8Bios[dstep]);
            if (pressed & kLB) GamepadDispatchKey('[');
            if (pressed & kRB) GamepadDispatchKey(']');
            if (pressed & kA) BIOS_AddKeyToBuffer(0x1C0D); /* Enter: Confirm */
            if (pressed & kB) BIOS_AddKeyToBuffer(0x011B); /* Esc: Cancel */
            if (pressed & kY) BIOS_AddKeyToBuffer(0x0F09); /* Tab: Map <-> Slot Cursor */
            return;
        }
    }

    /* ---- State 8: Main Map Exploration & Combat ---- */
    update_virtual_cursor();
    if ((pressed & kR3) || (rt_pressed && gp.vcur_vis_frames > 0)) {
        GamepadDispatchVirtualClick();
        return;
    }

    bool in_map_walkable = (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0 &&
                            mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) == 0 &&
                            mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) != 0 &&
                            mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)) == 0 &&
                            (g_rt.prof.ds_SelectMode == 0 || mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode)) == 0) &&
                            !U7HasPendingCommand(int16_t(mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_PendingCommand)))));
    if (in_map_walkable) {
        int dstep = poll_dir8_step();
        if (dstep >= 0) {
            TurnActiveActorToward(dstep);
            BIOS_AddKeyToBuffer(kDir8Bios[dstep]);
        }
    }
    if (EscMenuCanOpen()) {
        if (pressed & kA) {
            GamepadDispatchKey('e'); /* Front-tile Floating Context Menu */
        } else if (pressed & kB) {
            BIOS_AddKeyToBuffer(0x3920); /* Space: Pass turn */
        } else if (pressed & kX) {
            BIOS_AddKeyToBuffer(0x1E61); /* 'a': Attack (auto-locks closest enemy!) */
        } else if (pressed & kY) {
            GamepadDispatchKey('i'); /* Backpack / Equipment / Party Trade */
        } else if (pressed & kRB) {
            GamepadDispatchKey('p'); /* Party Overview & Character Attributes */
        } else if (pressed & kLB) {
            BIOS_AddKeyToBuffer(0x3062); /* 'b': Begin / Break Combat mode */
        } else if (lt_pressed) {
            BIOS_AddKeyToBuffer(0x1372); /* 'r': Rest / Camp */
        } else if (rt_pressed) {
            GamepadDispatchKey('h'); /* Quick Heal most wounded party member */
        } else if (pressed & kL3) {
            GamepadDispatchKey('o'); /* Cycle top-right native view */
        } else if (pressed & kBack) {
            GamepadDispatchKey(9); /* Tab: Interactive Automap */
        } else if (pressed & kStart) {
            GamepadDispatchKey(27); /* Esc: System Menu */
        }
    } else {
        /* Context-aware native DOS prompt helper (Rest Y/N, Rest hours, Guard, MD gun setting R/S/C) */
        int pkind = DetectNativeDosPromptKind();
        if (pkind == 1) { /* Rest until sunrise/sunset or Y/N */
            if (pressed & kA) BIOS_AddKeyToBuffer(0x1579); /* 'y' */
            else if (pressed & kX) BIOS_AddKeyToBuffer(0x316E); /* 'n' */
            else if (pressed & kB) BIOS_AddKeyToBuffer(0x011B); /* Esc */
        } else if (pkind == 2) { /* How many hours? (1-9) */
            if (pressed & kA) BIOS_AddKeyToBuffer(0x0938); /* '8' */
            else if (pressed & kX) BIOS_AddKeyToBuffer(0x0534); /* '4' */
            else if (pressed & kY) BIOS_AddKeyToBuffer(0x0231); /* '1' */
            else if (pressed & kB) BIOS_AddKeyToBuffer(0x011B); /* Esc */
        } else if (pkind == 3) { /* Who will guard? */
            if (pressed & kA) BIOS_AddKeyToBuffer(0x1C0D); /* Enter: no guard */
            else if (pressed & kX) BIOS_AddKeyToBuffer(0x0231); /* '1' */
            else if (pressed & kY) BIOS_AddKeyToBuffer(0x0332); /* '2' */
            else if (pressed & kB) BIOS_AddKeyToBuffer(0x011B); /* Esc */
        } else if (pkind == 4) { /* MD Belgian Combine / Ray Gun setting (C/R/S) */
            if (pressed & kA) BIOS_AddKeyToBuffer(0x2E63); /* 'c' Combination */
            else if (pressed & kX) BIOS_AddKeyToBuffer(0x1372); /* 'r' Rifle */
            else if (pressed & kY) BIOS_AddKeyToBuffer(0x1F73); /* 's' Shotgun */
            else if (pressed & kB) BIOS_AddKeyToBuffer(0x1C0D); /* Enter: keep current */
        } else {
            if (pressed & kA) BIOS_AddKeyToBuffer(0x1C0D);
            else if (pressed & kX) BIOS_AddKeyToBuffer(0x1579); /* 'y' */
            else if (pressed & kY) BIOS_AddKeyToBuffer(0x316E); /* 'n' */
            else if (pressed & kB) BIOS_AddKeyToBuffer(0x011B);
        }
    }
#endif
}

void WOU_ZH_DrawGamepadHudBar32(
    uint8_t *out_base, Bitu out_w, Bitu out_h, Bitu out_pitch,
    double sx, double sy, int scale_factor,
    unsigned int rs, unsigned int gs, unsigned int bs) {
    if (!g_wou_zh_hooks_active || !g_rt.gamepad_enabled || !g_rt.gamepad.mode_active) return;

    const char *hint = nullptr;
    if (g_rt.is_launcher) {
        hint = "[十字鍵/搖桿] 選單  ·  [A] 確認/繼續  ·  [B] 返回  ·  [X/Y] 選項 A/B  ·  [LB] 輸入預設名稱 Avatar";
    } else {
        if (g_rt.dgroup_seg == 0) return;
        /* Modals already adapt their own footer bars to gamepad legends */
        if (g_rt.esc_menu.IsOpen() || g_rt.party_modal.open || g_rt.trade_modal.open ||
            g_rt.cont_modal.open || g_rt.ctx_menu.open) {
            return;
        }
        bool in_talk_gets = WOU_ZH_IsInTalkInput();
        bool in_win2 = g_rt.win[2].active &&
                       (in_talk_gets ||
                        mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) != 0 ||
                        ReadCurrentClip().win_idx == 2);
        if (in_win2) {
            hint = (!in_talk_gets && g_rt.win2_waiting_pause)
                       ? "[A] 繼續  ·  [右搖桿] 捲動對話紀錄"
                       : "[←→] 選話題  ·  [A] 送出  ·  [B] 再見/取消  ·  [LB/RB] 翻頁  ·  [右搖桿] 捲動";
        } else if (g_rt.prof.ds_SelectMode != 0 &&
                   mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_SelectMode)) == 1 &&
                   mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)) != 0) {
            /* Aiming reticle draws its own gamepad legend directly on map viewport */
            return;
        } else if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0 &&
                   mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_InGetString)) == 0 &&
                   mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseOn)) != 0 &&
                   mem_readw(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_MouseMode)) == 0) {
            hint = (g_rt.gamepad.vcur_vis_frames > 0)
                       ? "[右搖桿] 移動游標  ·  [R3 / RT] 左鍵點擊  ·  [A] 前方互動  ·  [Start] 選單"
                       : "[A] 互動  [X] 攻擊  [Y] 背包  [RB] 隊伍  [LB] 戰鬥  [LT] 休息  [RT] 治療  [Back] 地圖  [Start] 選單";
        } else if (mem_readb(PhysMake(g_rt.dgroup_seg, g_rt.prof.ds_IsInConversation)) == 0) {
            int pkind = DetectNativeDosPromptKind();
            if (pkind == 1) hint = "[A] 是 (Y)  ·  [X] 否 (N)  ·  [B] 取消";
            else if (pkind == 2) hint = "[A] 休息 8 小時  ·  [X] 4 小時  ·  [Y] 1 小時  ·  [B] 取消";
            else if (pkind == 3) hint = "[A] 無人守夜 (Enter)  ·  [X] 1號隊員守夜  ·  [Y] 2號隊員守夜  ·  [B] 取消";
            else if (pkind == 4) hint = "[A] 複合模式 (C)  ·  [X] 步槍模式 (R)  ·  [Y] 霰彈模式 (S)  ·  [B] 保持原狀";
        }
    }
    if (!hint) return;

    int bar_h = int(11 * sy);
    int bar_y = int(out_h) - bar_h;
    int bar_x = int(4 * sx);
    int bar_w = int(out_w) - int(8 * sx);
    FillRectAlpha32(out_base, out_w, out_h, out_pitch, bar_x, bar_y, bar_w, bar_h, 16, 14, 12, 212, rs, gs, bs);
    DrawBoxOutline32(out_base, out_w, out_h, out_pitch, bar_x, bar_y, bar_w, bar_h, 1, 148, 122, 68, rs, gs, bs);
    DrawUtf8TextAligned32(out_base, out_w, out_h, out_pitch, bar_x + int(4 * sx), bar_y, bar_w - int(8 * sx), bar_h,
                          std::max(8, 4 * scale_factor + scale_factor / 4), hint, 1, 244, 232, 194, rs, gs, bs);
}

} /* namespace */
