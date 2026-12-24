#include "frame_grab.hpp"

#include <QCoreApplication>
#include <QMetaObject>

#include <algorithm>
#include <atomic>
#include <cstring>

#include <graphics/graphics.h>
#include <obs-module.h>

namespace FrameGrab {
namespace {

enum class Step { Idle, Render, Read, Done };

// `target` and `stage` belong to the graphics thread while the callback is registered, to the UI thread otherwise.
struct {
	std::atomic<Step> step = Step::Idle;
	gs_texrender_t *target = nullptr;
	gs_stagesurf_t *stage = nullptr;
	int w = 0, h = 0; // of the picture
	std::function<void(const QImage &)> done;
	unsigned id = 0; // counts grabs, so a late answer to a stopped one is ignored
} g;

// Scales the frame down on the GPU, cropped to the shape of the picture, and asks for a copy.
bool render()
{
	gs_texture_t *frame = obs_get_main_texture();
	gs_effect_t *area = obs_get_base_effect(OBS_EFFECT_AREA);
	obs_video_info ovi;
	if (!frame || !area || !obs_get_video_info(&ovi) || ovi.colorspace == VIDEO_CS_2100_PQ || ovi.colorspace == VIDEO_CS_2100_HLG)
		return false; // an HDR frame would need tone mapping; the pop-up does without a picture
	const float w = (float)gs_texture_get_width(frame), h = (float)gs_texture_get_height(frame);
	if (w < 1 || h < 1)
		return false;
	g.target = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	g.stage = gs_stagesurface_create(g.w, g.h, GS_BGRA);
	if (!g.target || !g.stage || !gs_texrender_begin(g.target, g.w, g.h))
		return false;
	const float scale = std::max(g.w / w, g.h / h), cw = g.w / scale, ch = g.h / scale;
	const float x = (w - cw) / 2, y = (h - ch) / 2;
	gs_ortho(x, x + cw, y, y + ch, -100.0f, 100.0f);
	vec2 dim, dimI;
	vec2_set(&dim, w, h);
	vec2_set(&dimI, 1.0f / w, 1.0f / h);
	if (gs_eparam_t *p = gs_effect_get_param_by_name(area, "base_dimension"))
		gs_effect_set_vec2(p, &dim);
	if (gs_eparam_t *p = gs_effect_get_param_by_name(area, "base_dimension_i"))
		gs_effect_set_vec2(p, &dimI);
	gs_effect_set_texture(gs_effect_get_param_by_name(area, "image"), frame);
	const bool srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(false);
	gs_blend_state_push();
	gs_enable_blending(false);
	while (gs_effect_loop(area, "Draw"))
		gs_draw_sprite(frame, 0, 0, 0);
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(srgb);
	gs_texrender_end(g.target);
	gs_stage_texture(g.stage, gs_texrender_get_texture(g.target));
	return true;
}

QImage read()
{
	uint8_t *data;
	uint32_t line;
	if (!gs_stagesurface_map(g.stage, &data, &line))
		return QImage();
	QImage img(g.w, g.h, QImage::Format_RGB32);
	for (int y = 0; y < g.h; y++)
		std::memcpy(img.scanLine(y), data + y * (size_t)line, (size_t)g.w * 4);
	gs_stagesurface_unmap(g.stage);
	return img;
}

void onRendered(void *);

void release()
{
	obs_remove_main_rendered_callback(onRendered, nullptr);
	obs_enter_graphics();
	gs_texrender_destroy(g.target);
	gs_stagesurface_destroy(g.stage);
	obs_leave_graphics();
	g.target = nullptr;
	g.stage = nullptr;
	g.step = Step::Idle;
	g.id++;
}

void finish(const QImage &img)
{
	g.step = Step::Done;
	QMetaObject::invokeMethod(
		qApp,
		[img, id = g.id] {
			if (id != g.id)
				return;
			auto done = std::move(g.done);
			release();
			if (!img.isNull() && done)
				done(img);
		},
		Qt::QueuedConnection);
}

// Graphics thread, after every frame. The copy is read one frame later, so the GPU is never waited for.
void onRendered(void *)
{
	if (g.step == Step::Render) {
		if (render())
			g.step = Step::Read;
		else
			finish(QImage());
	} else if (g.step == Step::Read) {
		finish(read());
	}
}

} // namespace

void grab(QSize size, std::function<void(const QImage &)> done)
{
	if (g.step != Step::Idle || size.isEmpty())
		return;
	g.w = size.width();
	g.h = size.height();
	g.done = std::move(done);
	g.step = Step::Render;
	obs_add_main_rendered_callback(onRendered, nullptr);
}

void stop()
{
	if (g.step == Step::Idle)
		return;
	g.done = nullptr;
	release();
}

} // namespace FrameGrab
