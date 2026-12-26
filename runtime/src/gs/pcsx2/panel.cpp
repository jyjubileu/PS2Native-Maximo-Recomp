// Part of ps2-native-recomp, GPL-3.0-or-later.
// Our quick menu and messages over the shown picture. PCSX2's devices draw their own on-screen text with Dear ImGui at the end of every
// present (RenderImGui: textured triangles, alpha blended, in window pixels). Dear ImGui is not here; this file answers in its place with
// one rectangle that carries our panel's picture, so no file of PCSX2 is changed for it.
#include "gs/pcsx2/pcsx2_gs.hpp"

#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/HW/GSTextureReplacements.h"
#include "ImGui/ImGuiManager.h"
#include "imgui.h"

#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace ps2::gs::pcsx2 {

namespace {

struct Panel
{
	std::vector<std::uint32_t> pixels; // kept, so that a lost graphics device gets the panel back and the same picture is not uploaded twice
	std::uint32_t width = 0, height = 0, x = 0, y = 0;
	GSTexture* texture = nullptr;
	bool on = false;
} g_panel;

// The player's picture beside a menu that is shown 4:3 in a 16:9 window (kVideoMenuArt): it covers the window, cut in the middle, and the
// two sides of it that the game leaves black are drawn.
struct Art
{
	std::string path;
	GSTexture* texture = nullptr;
} g_art;

void drop_art()
{
	if (g_art.texture)
		g_gs_device->Recycle(g_art.texture);
	g_art = {};
}

bool art_ready()
{
	if (!(ps2::video_options() & ps2::kVideoMenuArt) || ps2::widescreen())
		return false;
	if (g_art.path == ps2::g_menu_art_path)
		return g_art.texture != nullptr;
	drop_art();
	g_art.path = ps2::g_menu_art_path;
	GSTextureReplacements::ReplacementTexture png;
	const auto load = GSTextureReplacements::GetLoader(g_art.path);
	const u32 most = g_gs_device->GetMaxTextureSize();
	if (load && load(g_art.path, &png, true) && png.format == GSTexture::Format::Color && png.width <= most && png.height <= most)
	{
		for (std::size_t i = 3; i < png.data.size(); i += 4)
			png.data[i] = 0xFF;
		const int w = static_cast<int>(png.width), h = static_cast<int>(png.height);
		g_art.texture = g_gs_device->CreateTexture(w, h, 1, GSTexture::Format::Color);
		if (g_art.texture && !g_art.texture->Update(GSVector4i(0, 0, w, h), png.data.data(), static_cast<int>(png.pitch)))
		{
			g_gs_device->Recycle(g_art.texture);
			g_art.texture = nullptr;
		}
	}
	if (!g_art.texture)
		std::fprintf(stderr, "[menu-aspect] arte: sem imagem valida em %s; faixas pretas\n", g_art.path.c_str());
	return g_art.texture != nullptr;
}

void drop_texture()
{
	if (g_panel.texture)
		g_gs_device->Recycle(g_panel.texture);
	g_panel.texture = nullptr;
}

void upload()
{
	const int width = static_cast<int>(g_panel.width), height = static_cast<int>(g_panel.height);
	if (g_panel.texture && (g_panel.texture->GetWidth() != width || g_panel.texture->GetHeight() != height))
		drop_texture();
	if (!g_panel.texture)
		g_panel.texture = g_gs_device->CreateTexture(width, height, 1, GSTexture::Format::Color);
	if (g_panel.texture && !g_panel.texture->Update(GSVector4i(0, 0, width, height), g_panel.pixels.data(), width * 4))
		drop_texture();
}

} // namespace

// Between two presents, on the drawing thread. The picture goes to the graphics card only when it is another one.
void set_panel(const std::uint32_t* rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y)
{
	g_panel.on = rgba && width && height && g_gs_device && !dead() && width <= g_gs_device->GetMaxTextureSize() && height <= g_gs_device->GetMaxTextureSize();
	if (!g_panel.on)
		return;
	g_panel.x = x;
	g_panel.y = y;
	const std::size_t count = static_cast<std::size_t>(width) * height;
	if (g_panel.texture && g_panel.width == width && g_panel.height == height && !std::memcmp(g_panel.pixels.data(), rgba, count * 4))
		return;
	g_panel.pixels.assign(rgba, rgba + count);
	g_panel.width = width;
	g_panel.height = height;
	upload();
}

} // namespace ps2::gs::pcsx2

using namespace ps2::gs::pcsx2;

// Before the device goes: its textures go with it.
void ImGuiManager::Shutdown(bool)
{
	drop_texture();
	drop_art();
	device_closing();
}

// In a new device, after the old one was lost while the panel was up.
bool ImGuiManager::Initialize()
{
	if (g_panel.on)
		upload();
	return true;
}

const ImDrawData* ImGui::GetDrawData()
{
	static ImDrawVert corners[4], sides[8];
	static ImDrawIdx order[12] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
	static ImDrawCmd command, art;
	static ImDrawList list, art_list;
	static ImDrawList* lists[2];
	static ImDrawData data;
	data.CmdListsCount = 0;
	data.CmdLists = {2, lists};
	const float window_w = static_cast<float>(g_gs_device->GetWindowWidth()), window_h = static_cast<float>(g_gs_device->GetWindowHeight());
	const float bar = std::floor((window_w - std::floor(window_h * 4.0f / 3.0f + 0.5f)) * 0.5f);
	if (bar >= 1.0f && art_ready())
	{
		const float w = static_cast<float>(g_art.texture->GetWidth()), h = static_cast<float>(g_art.texture->GetHeight());
		const float scale = std::max(window_w / w, window_h / h);
		const auto corner = [&](float x, float y) {
			return ImDrawVert{{x, y}, {((x - window_w * 0.5f) / scale + w * 0.5f) / w, ((y - window_h * 0.5f) / scale + h * 0.5f) / h}, 0xFFFFFFFFu};
		};
		for (int i = 0; i < 8; i++)
		{
			const float from = i < 4 ? 0.0f : window_w - bar;
			sides[i] = corner(i & 1 ? from + bar : from, i & 2 ? window_h : 0.0f);
		}
		art.ClipRect = {0.0f, 0.0f, window_w, window_h};
		art.ElemCount = 12;
		art.TextureID = reinterpret_cast<ImTextureID>(g_art.texture->GetNativeHandle());
		art_list.CmdBuffer = {1, &art};
		art_list.IdxBuffer = {12, order};
		art_list.VtxBuffer = {8, sides};
		lists[data.CmdListsCount++] = &art_list;
	}
	if (!g_panel.on || !g_panel.texture)
		return &data;
	const float x0 = static_cast<float>(g_panel.x), y0 = static_cast<float>(g_panel.y);
	const float x1 = x0 + static_cast<float>(g_panel.width), y1 = y0 + static_cast<float>(g_panel.height);
	for (int i = 0; i < 4; i++)
		corners[i] = {{i & 1 ? x1 : x0, i & 2 ? y1 : y0}, {i & 1 ? 1.0f : 0.0f, i & 2 ? 1.0f : 0.0f}, 0xFFFFFFFFu};
	command.ClipRect = {x0, y0, x1, y1};
	command.ElemCount = 6;
	command.TextureID = reinterpret_cast<ImTextureID>(g_panel.texture->GetNativeHandle());
	list.CmdBuffer = {1, &command};
	list.IdxBuffer = {6, order};
	list.VtxBuffer = {4, corners};
	lists[data.CmdListsCount++] = &list;
	return &data;
}
