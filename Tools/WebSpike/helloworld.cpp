/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include "common.h"
#include "bgfx_utils.h"
#include "logo.h"
#include "imgui/imgui.h"

namespace
{

#include <stdio.h>
#if BX_PLATFORM_EMSCRIPTEN
#include <emscripten.h>
#endif
static void capsProbe()
{
	const bgfx::Caps* caps = bgfx::getCaps();
	printf("CAPS renderer=%s\n", bgfx::getRendererName(caps->rendererType) );
	printf("CAPS supported=0x%016llx compute=%d imageRW=%d index32=%d drawIndirect=%d blendIndep=%d cubeArray=%d multithreaded=%d\n"
		, (unsigned long long)caps->supported
		, !!(caps->supported & BGFX_CAPS_COMPUTE), !!(caps->supported & BGFX_CAPS_IMAGE_RW), !!(caps->supported & BGFX_CAPS_INDEX32)
		, !!(caps->supported & BGFX_CAPS_DRAW_INDIRECT), !!(caps->supported & BGFX_CAPS_BLEND_INDEPENDENT), !!(caps->supported & BGFX_CAPS_TEXTURE_CUBE_ARRAY)
		, !!(caps->supported & BGFX_CAPS_RENDERER_MULTITHREADED) );
	printf("CAPS limits maxTextureSize=%u maxTextureLayers=%u maxFBAttachments=%u maxTextureSamplers=%u maxDrawCalls=%u maxUniforms=%u\n"
		, caps->limits.maxTextureSize, caps->limits.maxTextureLayers, caps->limits.maxFBAttachments, caps->limits.maxTextureSamplers, caps->limits.maxDrawCalls, caps->limits.maxUniforms);
	struct F { bgfx::TextureFormat::Enum fmt; const char* name; };
	static const F s_f[] = {
		{ bgfx::TextureFormat::RGBA8, "RGBA8" }, { bgfx::TextureFormat::BGRA8, "BGRA8" }, { bgfx::TextureFormat::RGBA16F, "RGBA16F" },
		{ bgfx::TextureFormat::RGBA32F, "RGBA32F" }, { bgfx::TextureFormat::RG11B10F, "RG11B10F" }, { bgfx::TextureFormat::R8, "R8" },
		{ bgfx::TextureFormat::RG8, "RG8" }, { bgfx::TextureFormat::R16F, "R16F" }, { bgfx::TextureFormat::RG16F, "RG16F" },
		{ bgfx::TextureFormat::R32F, "R32F" }, { bgfx::TextureFormat::RG32F, "RG32F" }, { bgfx::TextureFormat::R16, "R16" }, { bgfx::TextureFormat::RGBA16, "RGBA16" },
		{ bgfx::TextureFormat::R32U, "R32U" }, { bgfx::TextureFormat::RGB10A2, "RGB10A2" },
		{ bgfx::TextureFormat::BC1, "BC1" }, { bgfx::TextureFormat::BC2, "BC2" }, { bgfx::TextureFormat::BC3, "BC3" },
		{ bgfx::TextureFormat::BC4, "BC4" }, { bgfx::TextureFormat::BC5, "BC5" }, { bgfx::TextureFormat::BC6H, "BC6H" }, { bgfx::TextureFormat::BC7, "BC7" },
		{ bgfx::TextureFormat::ETC2, "ETC2" }, { bgfx::TextureFormat::ASTC4x4, "ASTC4x4" },
		{ bgfx::TextureFormat::D16, "D16" }, { bgfx::TextureFormat::D24, "D24" }, { bgfx::TextureFormat::D24S8, "D24S8" }, { bgfx::TextureFormat::D32F, "D32F" },
	};
	for (const F& f : s_f)
	{
		const uint32_t c = caps->formats[f.fmt];
		const bool rt  = bgfx::isTextureValid(0, false, 1, f.fmt, BGFX_TEXTURE_RT);
		const bool arr = bgfx::isTextureValid(0, false, 4, f.fmt, BGFX_TEXTURE_NONE);
		const bool t3d = bgfx::isTextureValid(4, false, 1, f.fmt, BGFX_TEXTURE_NONE);
		printf("FMT %-9s caps=0x%05x 2d=%d emu=%d srgb=%d 3d=%d cube=%d fb=%d fbmsaa=%d mipgen=%d | validRT=%d valid2DArray=%d valid3D=%d\n", f.name, c
			, !!(c & BGFX_CAPS_FORMAT_TEXTURE_2D), !!(c & BGFX_CAPS_FORMAT_TEXTURE_2D_EMULATED), !!(c & BGFX_CAPS_FORMAT_TEXTURE_2D_SRGB)
			, !!(c & BGFX_CAPS_FORMAT_TEXTURE_3D), !!(c & BGFX_CAPS_FORMAT_TEXTURE_CUBE), !!(c & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER)
			, !!(c & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER_MSAA), !!(c & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN), rt, arr, t3d);
	}
#if BX_PLATFORM_EMSCRIPTEN
	EM_ASM({
		var c = document.createElement('canvas'); var gl = c.getContext('webgl2');
		if (!gl) { out('GL no webgl2'); return; }
		var dbg = gl.getExtension('WEBGL_debug_renderer_info');
		out('GL ua=' + navigator.userAgent);
		out('GL renderer=' + (dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER)));
		out('GL limits vertexUniformVectors=' + gl.getParameter(gl.MAX_VERTEX_UNIFORM_VECTORS) + ' fragmentUniformVectors=' + gl.getParameter(gl.MAX_FRAGMENT_UNIFORM_VECTORS)
			+ ' textureImageUnits=' + gl.getParameter(gl.MAX_TEXTURE_IMAGE_UNITS) + ' vertexTextureUnits=' + gl.getParameter(gl.MAX_VERTEX_TEXTURE_IMAGE_UNITS)
			+ ' combinedUnits=' + gl.getParameter(gl.MAX_COMBINED_TEXTURE_IMAGE_UNITS) + ' varyingVectors=' + gl.getParameter(gl.MAX_VARYING_VECTORS)
			+ ' drawBuffers=' + gl.getParameter(gl.MAX_DRAW_BUFFERS) + ' maxTex=' + gl.getParameter(gl.MAX_TEXTURE_SIZE) + ' max3D=' + gl.getParameter(gl.MAX_3D_TEXTURE_SIZE)
			+ ' maxLayers=' + gl.getParameter(gl.MAX_ARRAY_TEXTURE_LAYERS) + ' samples=' + gl.getParameter(gl.MAX_SAMPLES));
		out('GL extensions=' + gl.getSupportedExtensions().join(' '));
		function fbo(name, ifmt, fmt, type) {
			var t = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, t);
			gl.texImage2D(gl.TEXTURE_2D, 0, ifmt, 4, 4, 0, fmt, type, null);
			var e1 = gl.getError();
			var f = gl.createFramebuffer(); gl.bindFramebuffer(gl.FRAMEBUFFER, f);
			gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
			var s = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
			out('RAWFBO ' + name + ' texImageError=' + e1 + ' complete=' + (s == gl.FRAMEBUFFER_COMPLETE));
			gl.bindFramebuffer(gl.FRAMEBUFFER, null);
		}
		fbo('RGBA16F(before EXT_color_buffer_float)', gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT);
		out('EXT enable EXT_color_buffer_float=' + !!gl.getExtension('EXT_color_buffer_float') + ' EXT_color_buffer_half_float=' + !!gl.getExtension('EXT_color_buffer_half_float')
			+ ' OES_texture_float_linear=' + !!gl.getExtension('OES_texture_float_linear') + ' EXT_float_blend=' + !!gl.getExtension('EXT_float_blend')
			+ ' s3tc=' + !!gl.getExtension('WEBGL_compressed_texture_s3tc') + ' s3tc_srgb=' + !!gl.getExtension('WEBGL_compressed_texture_s3tc_srgb')
			+ ' rgtc(BC4/5)=' + !!gl.getExtension('EXT_texture_compression_rgtc') + ' bptc(BC6/7)=' + !!gl.getExtension('EXT_texture_compression_bptc')
			+ ' etc=' + !!gl.getExtension('WEBGL_compressed_texture_etc') + ' astc=' + !!gl.getExtension('WEBGL_compressed_texture_astc')
			+ ' norm16=' + !!gl.getExtension('EXT_texture_norm16') + ' aniso=' + !!gl.getExtension('EXT_texture_filter_anisotropic'));
		fbo('RGBA16F', gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT);
		fbo('RGBA32F', gl.RGBA32F, gl.RGBA, gl.FLOAT);
		fbo('R32F', gl.R32F, gl.RED, gl.FLOAT);
		fbo('R16F', gl.R16F, gl.RED, gl.HALF_FLOAT);
		fbo('RG11B10F', gl.R11F_G11F_B10F, gl.RGB, gl.UNSIGNED_INT_10F_11F_11F_REV);
		fbo('RGBA8', gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE);
		fbo('BGRA(0x80E1 as format, RGBA8 internal)', gl.RGBA8, 0x80E1, gl.UNSIGNED_BYTE);
		fbo('BGRA(0x80E1 as internal+format)', 0x80E1, 0x80E1, gl.UNSIGNED_BYTE);
		(function() {
			var t = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, t);
			gl.texImage2D(gl.TEXTURE_2D, 0, gl.DEPTH_COMPONENT24, 4, 4, 0, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, null);
			gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_COMPARE_MODE, gl.COMPARE_REF_TO_TEXTURE);
			gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_COMPARE_FUNC, gl.LEQUAL);
			gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
			var e = gl.getError();
			var f = gl.createFramebuffer(); gl.bindFramebuffer(gl.FRAMEBUFFER, f);
			gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.TEXTURE_2D, t, 0);
			out('RAW shadowSampler(D24 compare LEQUAL, linear) error=' + e + ' depthOnlyFboComplete=' + (gl.checkFramebufferStatus(gl.FRAMEBUFFER) == gl.FRAMEBUFFER_COMPLETE));
			gl.bindFramebuffer(gl.FRAMEBUFFER, null);
			var t3 = gl.createTexture(); gl.bindTexture(gl.TEXTURE_3D, t3);
			gl.texImage3D(gl.TEXTURE_3D, 0, gl.RGBA16F, 4, 4, 4, 0, gl.RGBA, gl.HALF_FLOAT, null);
			out('RAW tex3D RGBA16F error=' + gl.getError());
			var ta = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D_ARRAY, ta);
			gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.RGBA8, 4, 4, 4, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
			out('RAW tex2DArray RGBA8 error=' + gl.getError());
			gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.DEPTH_COMPONENT24, 4, 4, 4, 0, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, null);
			out('RAW tex2DArray D24 error=' + gl.getError());
		})();
		out('PROBE done');
	});
#endif
}


class ExampleHelloWorld : public entry::AppI
{
public:
	ExampleHelloWorld(const char* _name, const char* _description, const char* _url)
		: entry::AppI(_name, _description, _url)
	{
	}

	void init(int32_t _argc, const char* const* _argv, uint32_t _width, uint32_t _height) override
	{
		Args args(_argc, _argv);

		m_width  = _width;
		m_height = _height;
		m_debug  = BGFX_DEBUG_TEXT;
		m_reset  = BGFX_RESET_VSYNC;

		bgfx::Init init;
		init.type     = args.m_type;
		init.vendorId = args.m_pciId;
		init.swapChain.nwh     = entry::getNativeWindowHandle(entry::kDefaultWindowHandle);
		init.swapChain.ndt     = entry::getNativeDisplayHandle();
		init.platformData.type = entry::getNativeWindowHandleType();
		init.swapChain.width  = m_width;
		init.swapChain.height = m_height;
		init.reset  = m_reset;
		bgfx::init(init);
		bgfx::frame();
		capsProbe();

		// Enable debug text.
		bgfx::setDebug(m_debug);

		// Set view 0 clear state.
		bgfx::setViewClear(0
			, BGFX_CLEAR_COLOR|BGFX_CLEAR_DEPTH
			, 0x303030ff
			, 1.0f
			, 0
			);

		imguiCreate();
	}

	virtual int shutdown() override
	{
		imguiDestroy();

		// Shutdown bgfx.
		bgfx::shutdown();

		return 0;
	}

	bool update() override
	{
		if (!entry::processEvents(m_width, m_height, m_debug, m_reset, &m_mouseState) )
		{
			imguiBeginFrame(m_mouseState.m_mx
				,  m_mouseState.m_my
				, (m_mouseState.m_buttons[entry::MouseButton::Left  ] ? IMGUI_MBUT_LEFT   : 0)
				| (m_mouseState.m_buttons[entry::MouseButton::Right ] ? IMGUI_MBUT_RIGHT  : 0)
				| (m_mouseState.m_buttons[entry::MouseButton::Middle] ? IMGUI_MBUT_MIDDLE : 0)
				,  m_mouseState.m_mz
				, uint16_t(m_width)
				, uint16_t(m_height)
				);

			showExampleDialog(this);

			imguiEndFrame();

			// Set view 0 default viewport.
			bgfx::setViewRect(0, 0, 0, uint16_t(m_width), uint16_t(m_height) );

			// This dummy draw call is here to make sure that view 0 is cleared
			// if no other draw calls are submitted to view 0.
			bgfx::touch(0);

			// Use debug font to print information about this example.
			bgfx::dbgTextClear();

			const bgfx::Stats* stats = bgfx::getStats();

			bgfx::dbgTextImage(
				  bx::max<uint16_t>(uint16_t(stats->textWidth/2), 20)-20
				, bx::max<uint16_t>(uint16_t(stats->textHeight/2),  6)-6
				, 40
				, 12
				, s_logo
				, 160
				);
			bgfx::dbgTextPrintf(0, 1, 0x0f, "Color can be changed with ANSI \x1b[9;me\x1b[10;ms\x1b[11;mc\x1b[12;ma\x1b[13;mp\x1b[14;me\x1b[0m code too.");

			bgfx::dbgTextPrintf(80, 1, 0x0f, "\x1b[;0m    \x1b[;1m    \x1b[; 2m    \x1b[; 3m    \x1b[; 4m    \x1b[; 5m    \x1b[; 6m    \x1b[; 7m    \x1b[0m");
			bgfx::dbgTextPrintf(80, 2, 0x0f, "\x1b[;8m    \x1b[;9m    \x1b[;10m    \x1b[;11m    \x1b[;12m    \x1b[;13m    \x1b[;14m    \x1b[;15m    \x1b[0m");

			bgfx::dbgTextPrintf(0, 2, 0x0f, "Backbuffer %dW x %dH in pixels, debug text %dW x %dH in characters."
				, stats->width
				, stats->height
				, stats->textWidth
				, stats->textHeight
				);

			// Advance to next frame. Rendering thread will be kicked to
			// process submitted rendering primitives.
			bgfx::frame();

			return true;
		}

		return false;
	}

	entry::MouseState m_mouseState;

	uint32_t m_width;
	uint32_t m_height;
	uint32_t m_debug;
	uint32_t m_reset;
};

} // namespace

ENTRY_IMPLEMENT_MAIN(
	  ExampleHelloWorld
	, "00-helloworld"
	, "Initialization and debug text."
	, "https://bkaradzic.github.io/bgfx/examples.html#helloworld"
	);
