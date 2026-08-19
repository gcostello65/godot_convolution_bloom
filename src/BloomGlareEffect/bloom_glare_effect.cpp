#include "bloom_glare_effect.hpp"

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/render_scene_buffers.hpp>
#include <godot_cpp/classes/render_scene_buffers_rd.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/typed_array.hpp>
#define _USE_MATH_DEFINES // Must be defined BEFORE including cmath
#include <cmath>
#include <godot_cpp/variant/utility_functions.hpp>
#include <godot_cpp/classes/rd_texture_view.hpp>
#include <godot_cpp/classes/rd_texture_format.hpp>


using namespace godot;

namespace {
    constexpr uint64_t LOG_EVERY_N_FRAMES = 60;

    // Loud, obviously-fake colors so the extension's on/off toggle is
    // trivially visible with zero real bloom math implemented yet. Delete
    // this once the actual bright-pass -> FFT -> convolve -> composite
    // pipeline lands and replace the clear below with the real composite.
    constexpr uint64_t PLACEHOLDER_COLOR_HOLD_FRAMES = 30;
    const Color PLACEHOLDER_PALETTE[] = {
        Color(1.0, 0.0, 0.85),  // hot pink
        Color(0.1, 1.0, 0.2),   // lime
        Color(0.1, 0.9, 1.0),   // cyan
        Color(1.0, 0.55, 0.0),  // orange
        Color(0.7, 0.1, 1.0),   // purple
    };
    constexpr int PLACEHOLDER_PALETTE_SIZE = sizeof(PLACEHOLDER_PALETTE) / sizeof(PLACEHOLDER_PALETTE[0]);
}

void BloomGlareEffect::_bind_methods() {
    ClassDB::bind_method(
            D_METHOD("set_psf", "psf"),
            &BloomGlareEffect::set_psf);
    ClassDB::bind_method(
            D_METHOD("get_psf"),
            &BloomGlareEffect::get_psf);

    ClassDB::bind_method(
            D_METHOD("set_intensity", "intensity"),
            &BloomGlareEffect::set_intensity);
    ClassDB::bind_method(
            D_METHOD("get_intensity"),
            &BloomGlareEffect::get_intensity);

    ADD_PROPERTY(
            PropertyInfo(
                    Variant::OBJECT,
                    "psf",
                    PROPERTY_HINT_RESOURCE_TYPE,
                    "PSFProvider"
            ),
            "set_psf",
            "get_psf");
    ADD_PROPERTY(
            PropertyInfo(
                    Variant::FLOAT,
                    "intensity"
            ),
            "set_intensity",
            "get_intensity");
}

//
// ~~~~~~ Baking Airy PSF, Keeping here for initial testing and will cleanup later into own class
void bakeAiryPsf(PackedFloat32Array *kernel, int N) {
    float airyRadius = 20.0f;
    int center = N / 2;
    float pixelBrightness;

    float running_sum_normalizer = 0.0f;

    for (int i = 0; i < N; i++) {
        for (int j = 0; j < N; j++) {
            // Calculating distance from center
            float dx = (float)i - float(center);
            float dy = (float)j - float(center);

            float radius = sqrt(dx*dx + dy*dy);

            if (radius < 0.0001) {
                pixelBrightness = 1.0f;
            } else {
                float bessel_arg = M_PI * radius / airyRadius;
                pixelBrightness = pow(2.0 * j1(bessel_arg) / bessel_arg, 2.0);
            }
            kernel->set((N * j) + i, pixelBrightness);
            running_sum_normalizer += pixelBrightness;
        }
    }

    // Normalize values. This can be slow for now since will be in startup
    for (int i = 0; i < N; i++) {
        for (int j = 0; j < N; j++) {
            int kernelIndex = (N * j) + i;
            double kernelVal = kernel->get(kernelIndex);
            kernel->set(kernelIndex, kernelVal / running_sum_normalizer);
        }
    }
}


BloomGlareEffect::BloomGlareEffect() {
    set_effect_callback_type(EFFECT_CALLBACK_TYPE_POST_TRANSPARENT);
    set_needs_motion_vectors(false);

    Ref<RDTextureFormat> format;
    format.instantiate();

    format->set_width(256);
    format->set_height(256);
    format->set_format(RenderingDevice::DataFormat::DATA_FORMAT_R32_SFLOAT);
    format->set_usage_bits(RenderingDevice::TextureUsageBits::TEXTURE_USAGE_STORAGE_BIT
                          | RenderingDevice::TextureUsageBits::TEXTURE_USAGE_CAN_UPDATE_BIT);

    /*
     * kernel_float_array : PackedFloat32Array = flatten(kernel)   # row-major
        kernel_bytes : PackedByteArray = kernel_float_array.to_byte_array()

        texture_rid = rd.texture_create(format, RDTextureView.new(), [kernel_bytes])*/

    PackedFloat32Array *kernel_float_array = new PackedFloat32Array();
    kernel_float_array->resize(256 * 256);
    bakeAiryPsf(kernel_float_array, 256);

    RenderingDevice *rendering_device = RenderingServer::get_singleton()->get_rendering_device();
    PackedByteArray kernel_bytes = kernel_float_array->to_byte_array();

    Ref<RDTextureView> textureView;
    textureView.instantiate();

    TypedArray<PackedByteArray> data;
    data.push_back(kernel_bytes);
    kernelTexture = rendering_device->texture_create(format, textureView, data);
}

BloomGlareEffect::~BloomGlareEffect() {
}

void BloomGlareEffect::set_psf(const Ref<PSFProvider> &p_psf) {
    psf = p_psf;
}

Ref<PSFProvider> BloomGlareEffect::get_psf() const {
    return psf;
}

void BloomGlareEffect::set_intensity(float p_intensity) {
    intensity = p_intensity;
}

float BloomGlareEffect::get_intensity() const {
    return intensity;
}

void BloomGlareEffect::_render_callback(int32_t p_effect_callback_type, RenderData *p_render_data) {
    if (p_render_data == nullptr) {
        return;
    }

    RenderingDevice *rendering_device = RenderingServer::get_singleton()->get_rendering_device();
    if (rendering_device == nullptr) {
        return;
    }

    RenderSceneBuffersRD *scene_buffers = Object::cast_to<RenderSceneBuffersRD>(
            p_render_data->get_render_scene_buffers().ptr());
    if (scene_buffers == nullptr) {
        return;
    }

    RID color_rid = scene_buffers->get_color_texture();

    /*
     * Next steps:
     * - Write out the compute shader to threshold the hdr image. This should be a compute shader
     *      ~ Note: the glsl shaders should be compiled to spirv with the shader_compile_spirv_from_source() and then cached with shader_create_from_spirv() and accessed from there
     *        Could also be put into pipeline with descriptors and cache the pipeline. Need to remember that RID should be cached and that is only alive as long as the RenderingDevice is so be careful and maybe have a reset pipeline
     * - Do a draw_list_begin/end and just draw the texture as a framebuffer (?) Do I need the framebuffer?
     * - On init, make the psf kernel. First should just be Airy disk, eventually can have many cached and swap out etc
     * - Figure out the fft, it should not need its own compute pass, it handles that on its own with the low-level handles
     * - Multiple after FFT, then iFFT, then draw
     * - Might need some tonemapping and will need to tackle that as we see it. */

    TypedArray<RID> fb_textures;
    fb_textures.push_back(color_rid);
    RID framebuffer = rendering_device->framebuffer_create(fb_textures, -1, 1);
    if (framebuffer.is_valid()) {
        PackedColorArray clear_colors;
        clear_colors.push_back(PLACEHOLDER_PALETTE[0]);
        int64_t draw_list = rendering_device->draw_list_begin(
                framebuffer, RenderingDevice::DRAW_CLEAR_COLOR_ALL, clear_colors);
        if (draw_list != 0) {
            rendering_device->draw_list_end();
        }
        rendering_device->free_rid(framebuffer);
    }
}
