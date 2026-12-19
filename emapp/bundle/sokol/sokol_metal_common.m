#import <Metal/Metal.h>

#define SOKOL_IMPL
#define SGX_CUSTOM_END_PASS
// Sokol's offscreen MSAA surfaces use private storage. MME can load the
// same surface in a later pass, so keep its samples as well as the resolve.
#if defined(SOKOL_METAL_MACOS)
#define MTLStoreActionMultisampleResolve MTLStoreActionStoreAndMultisampleResolve
#endif
#include "./sokol_delegate.c"
#undef MTLStoreActionMultisampleResolve

static id<MTLComputePipelineState> sgx_texture_value_pipeline;
static unsigned int sgx_debug_group_depth;

SGX_API_DECL void APIENTRY
sgx_end_pass(void)
{
    const _sg_pass_t *pass = _sg.pass_valid && _sg.mtl.pass_valid && _sg.cur_pass.id != SG_INVALID_ID
        ? _sg_lookup_pass(&_sg.pools, _sg.cur_pass.id)
        : NULL;
    sg_end_pass();
    if (pass) {
        // Downsample the resolved texture on the same command buffer. Rendering
        // a smaller mip against a full-size multisample surface is invalid.
        id<MTLBlitCommandEncoder> blit = nil;
        for (int i = 0; i < pass->cmn.num_color_atts; ++i) {
            const _sg_image_t *image = pass->mtl.color_atts[i].image;
            if (pass->cmn.color_atts[i].mip_level == 0 && image->cmn.num_mipmaps > 1 &&
                _sg.formats[image->cmn.pixel_format].filter) {
                id<MTLTexture> texture = _sg_mtl_id(image->mtl.tex[image->cmn.active_slot]);
                if (texture.mipmapLevelCount > 1) {
                    if (!blit) {
                        blit = [_sg.mtl.cmd_buffer blitCommandEncoder];
                    }
                    [blit generateMipmapsForTexture:texture];
                }
            }
        }
        [blit endEncoding];
    }
}

static void
sgx_read_image_core(const _sg_image_t *image_ptr, sg_buffer buffer, void *data, size_t size)
{
    uint32_t texture_pool_index, buffer_pool_index;
    _sg_buffer_t *buffer_ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (buffer_ptr) {
        buffer_pool_index = buffer_ptr->mtl.buf[buffer_ptr->cmn.active_slot];
        if (image_ptr->mtl.depth_tex != _SG_MTL_INVALID_SLOT_INDEX) {
            texture_pool_index = image_ptr->mtl.depth_tex;
        }
        else {
            texture_pool_index = image_ptr->mtl.tex[image_ptr->cmn.active_slot];
        }
        __unsafe_unretained id<MTLTexture> source = _sg_mtl_id(texture_pool_index);
        __unsafe_unretained id<MTLBuffer> dest = _sg_mtl_id(buffer_pool_index);
        if (source && dest) {
            const int width = image_ptr->cmn.width, height = image_ptr->cmn.height;
            id<MTLCommandBuffer> mtl_command_buffer = [_sg.mtl.cmd_queue commandBuffer];
            id<MTLBlitCommandEncoder> mtl_blitter = [mtl_command_buffer blitCommandEncoder];
            size_t stride = size / height;
            [mtl_blitter copyFromTexture:source
                         sourceSlice:0
                         sourceLevel:0
                         sourceOrigin:MTLOriginMake(0, 0, 0)
                         sourceSize:MTLSizeMake(width, height, 1)
                         toBuffer:dest
                         destinationOffset:0
                         destinationBytesPerRow:stride
                         destinationBytesPerImage:size];
            [mtl_blitter synchronizeResource:dest];
            [mtl_blitter endEncoding];
            [mtl_command_buffer commit];
            [mtl_command_buffer waitUntilCompleted];
            memcpy(data, dest.contents, size);
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_setup(const sg_desc *desc)
{
    sg_setup(desc);
#if defined(SOKOL_METAL_MACOS)
    // The bundled Sokol assumes all Mac GPUs can filter and resolve FP32.
    if (@available(macOS 11.0, *)) {
        const sg_pixel_format formats[] = { SG_PIXELFORMAT_R32F, SG_PIXELFORMAT_RG32F, SG_PIXELFORMAT_RGBA32F };
        for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
            sg_pixelformat_info *info = &_sg.formats[formats[i]];
            info->filter = _sg.mtl.device.supports32BitFloatFiltering;
            info->msaa = _sg.mtl.device.supports32BitMSAA;
        }
    }
#endif
}

SGX_API_DECL void APIENTRY
sgx_shutdown(void)
{
    _SG_OBJC_RELEASE(sgx_texture_value_pipeline);
    sgx_debug_group_depth = 0;
    sg_shutdown();
}

SGX_API_DECL void
sgx_label_buffer(sg_buffer buffer, const char *text)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (ptr && text) {
        uint32_t pool_index = ptr->mtl.buf[ptr->cmn.active_slot];
        __unsafe_unretained id<MTLBuffer> mtl_buf = _sg_mtl_id(pool_index);
        NSString *label = [[NSString alloc] initWithUTF8String:text];
        mtl_buf.label = label;
    }
}

SGX_API_DECL void
sgx_label_image(sg_image image, const char *text)
{
    _sg_image_t *ptr = _sg_lookup_image(&_sg.pools, image.id);
    if (ptr && text) {
        uint32_t pool_index;
        if (ptr->mtl.msaa_tex != _SG_MTL_INVALID_SLOT_INDEX) {
            pool_index = ptr->mtl.msaa_tex;
        }
        else if (ptr->mtl.depth_tex != _SG_MTL_INVALID_SLOT_INDEX) {
            pool_index = ptr->mtl.depth_tex;
        }
        else {
            pool_index = ptr->mtl.tex[ptr->cmn.active_slot];
        }
        if (pool_index != _SG_MTL_INVALID_SLOT_INDEX) {
            __unsafe_unretained id<MTLTexture> mtl_tex = _sg_mtl_id(pool_index);
            NSString *label = [[NSString alloc] initWithUTF8String:text];
            mtl_tex.label = label;
        }
    }
}

SGX_API_DECL void
sgx_label_shader(sg_shader shader, const char *text)
{
    _sg_shader_t *ptr = _sg_lookup_shader(&_sg.pools, shader.id);
    if (ptr && text) {
        uint32_t pool_index_vs = ptr->mtl.stage[SG_SHADERSTAGE_VS].mtl_func;
        uint32_t pool_index_fs = ptr->mtl.stage[SG_SHADERSTAGE_FS].mtl_func;
        if (pool_index_vs != _SG_MTL_INVALID_SLOT_INDEX && pool_index_fs != _SG_MTL_INVALID_SLOT_INDEX) {
            NSString *label = [[NSString alloc] initWithUTF8String:text];
            __unsafe_unretained id<MTLFunction> mtl_func_vert = _sg_mtl_id(pool_index_vs);
            mtl_func_vert.label = label;
            __unsafe_unretained id<MTLFunction> mtl_func_frag = _sg_mtl_id(pool_index_fs);
            mtl_func_frag.label = label;
        }
    }
}

SGX_API_DECL void
sgx_label_pass(sg_pass pass, const char *text)
{
    _SOKOL_UNUSED(pass);
    if (_sg.mtl.cmd_encoder && text) {
        NSString *label = [[NSString alloc] initWithUTF8String:text];
        _sg.mtl.cmd_encoder.label = label;
    }
}

SGX_API_DECL void
sgx_label_pipeline(sg_pipeline pipeline, const char *text)
{
    _sg_pipeline_t *ptr = _sg_lookup_pipeline(&_sg.pools, pipeline.id);
    if (ptr && text) {
#if 0
        uint32_t pool_index = ptr->mtl.rps;
        if (pool_index != _SG_MTL_INVALID_SLOT_INDEX) {
            __unsafe_unretained id<MTLRenderPipelineState> mtl_rps = _sg_mtl_id(pool_index);
            NSString *label = [[NSString alloc] initWithUTF8String:text];
            mtl_rps.label = label;
        }
        pool_index = ptr->mtl.dss;
        if (pool_index != _SG_MTL_INVALID_SLOT_INDEX) {
            __unsafe_unretained id<MTLDepthStencilState> mtl_dss = _sg_mtl_id(pool_index);
            NSString *label = [[NSString alloc] initWithUTF8String:text];
            mtl_dss.label = label;
        }
#endif
    }
}

SGX_API_DECL void
sgx_push_group(const char *text)
{

    if (@available(macOS 10.13, *)) {
        if (_sg.mtl.cmd_buffer && text) {
            NSString *label = [NSString stringWithUTF8String:text];
            [_sg.mtl.cmd_buffer pushDebugGroup:label];
            ++sgx_debug_group_depth;
            sg_push_debug_group(text);
        }
    }
}

SGX_API_DECL void
sgx_pop_group(void)
{
    if (@available(macOS 10.13, *)) {
        if (_sg.mtl.cmd_buffer && sgx_debug_group_depth) {
            [_sg.mtl.cmd_buffer popDebugGroup];
            --sgx_debug_group_depth;
            sg_pop_debug_group();
        }
    }
}

// TEXTUREVALUE is an array of float4 registers, not a raw screenshot. Metal
// converts half/normalized inputs, channel order and sRGB when loading texels.
static NSString *const sgx_texture_value_source =
    @"#include <metal_stdlib>\n"
    @"using namespace metal;\n"
    @"kernel void read_texture_value(texture2d<float, access::read> src [[texture(0)]],\n"
    @"    device float4 *dst [[buffer(0)]], constant uint &count [[buffer(1)]],\n"
    @"    uint index [[thread_position_in_grid]]) {\n"
    @"    if (index < count) {\n"
    @"        uint width = src.get_width();\n"
    @"        dst[index] = src.read(uint2(index % width, index / width), 0);\n"
    @"    }\n"
    @"}\n";

static bool
sgx_prepare_texture_value_pipeline(void)
{
    if (!sgx_texture_value_pipeline) {
        NSError *error = nil;
        id<MTLLibrary> library = [_sg.mtl.device newLibraryWithSource:sgx_texture_value_source options:nil error:&error];
        id<MTLFunction> function = [library newFunctionWithName:@"read_texture_value"];
        if (function) {
            sgx_texture_value_pipeline = [_sg.mtl.device newComputePipelineStateWithFunction:function error:&error];
        }
        _SG_OBJC_RELEASE(function);
        _SG_OBJC_RELEASE(library);
        if (!sgx_texture_value_pipeline) {
            NSLog(@"[sgx] Cannot prepare TEXTUREVALUE: %@", error);
        }
    }
    return sgx_texture_value_pipeline != nil;
}

static void
sgx_finish_texture_value_commands(id<MTLCommandBuffer> commands)
{
    // Sokol enqueues the draw and presentation buffers together. Submitting a
    // third buffer and waiting on it here would block behind this very frame.
    // Drain both without presenting, then resume the same uniform buffer slot.
    if (commands != _sg.mtl.cmd_buffer) {
        [commands commit];
        [commands waitUntilCompleted];
        return;
    }
    if (@available(macOS 10.13, *)) {
        for (unsigned int i = 0; i < sgx_debug_group_depth; ++i) {
            [commands popDebugGroup];
        }
    }
    [commands commit];
    [_sg.mtl.present_cmd_buffer commit];
    [_sg.mtl.present_cmd_buffer waitUntilCompleted];
    [commands waitUntilCompleted];
    dispatch_semaphore_t semaphore = _sg.mtl.sem;
    dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
    _sg.mtl.cmd_buffer = [_sg.mtl.cmd_queue commandBufferWithUnretainedReferences];
    _sg.mtl.present_cmd_buffer = [_sg.mtl.cmd_queue commandBuffer];
    [_sg.mtl.cmd_buffer enqueue];
    [_sg.mtl.present_cmd_buffer enqueue];
    [_sg.mtl.present_cmd_buffer addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
        _SOKOL_UNUSED(buffer);
        dispatch_semaphore_signal(semaphore);
    }];
    if (@available(macOS 10.13, *)) {
        for (unsigned int i = 0; i < sgx_debug_group_depth; ++i) {
            [_sg.mtl.cmd_buffer pushDebugGroup:@"Resumed after TEXTUREVALUE"];
        }
    }
}

SGX_API_DECL void
sgx_read_image(sg_image image, sg_buffer buffer, void *data, size_t size)
{
    if (!data || !size) {
        return;
    }
    memset(data, 0, size);
    const _sg_image_t *ptr = _sg_lookup_image(&_sg.pools, image.id);
    const _sg_buffer_t *staging = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (!ptr || !staging || _sg.mtl.in_pass || ptr->cmn.type != SG_IMAGETYPE_2D ||
        ptr->slot.state != SG_RESOURCESTATE_VALID || staging->slot.state != SG_RESOURCESTATE_VALID) {
        return;
    }
    switch (ptr->cmn.pixel_format) {
    case SG_PIXELFORMAT_R8UI: case SG_PIXELFORMAT_R8SI: case SG_PIXELFORMAT_R16UI: case SG_PIXELFORMAT_R16SI:
    case SG_PIXELFORMAT_RG8UI: case SG_PIXELFORMAT_RG8SI: case SG_PIXELFORMAT_R32UI: case SG_PIXELFORMAT_R32SI:
    case SG_PIXELFORMAT_RG16UI: case SG_PIXELFORMAT_RG16SI: case SG_PIXELFORMAT_RGBA8UI: case SG_PIXELFORMAT_RGBA8SI:
    case SG_PIXELFORMAT_RG32UI: case SG_PIXELFORMAT_RG32SI: case SG_PIXELFORMAT_RGBA16UI: case SG_PIXELFORMAT_RGBA16SI:
    case SG_PIXELFORMAT_RGBA32UI: case SG_PIXELFORMAT_RGBA32SI:
    case SG_PIXELFORMAT_DEPTH: case SG_PIXELFORMAT_DEPTH_STENCIL:
        return;
    default:
        break;
    }
    id<MTLTexture> texture = _sg_mtl_id(ptr->mtl.tex[ptr->cmn.active_slot]);
    id<MTLBuffer> dest = _sg_mtl_id(staging->mtl.buf[staging->cmn.active_slot]);
    const size_t stride = 4 * sizeof(float);
    const uint32_t count = (uint32_t) MIN(MIN(size, dest.length) / stride, texture.width * texture.height);
    if (!count || !sgx_prepare_texture_value_pipeline()) {
        return;
    }
    id<MTLCommandBuffer> commands = _sg.mtl.cmd_buffer ?: [_sg.mtl.cmd_queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:sgx_texture_value_pipeline];
    [encoder setTexture:texture atIndex:0];
    [encoder setBuffer:dest offset:0 atIndex:0];
    [encoder setBytes:&count length:sizeof(count) atIndex:1];
    const NSUInteger width = sgx_texture_value_pipeline.threadExecutionWidth;
    [encoder dispatchThreadgroups:MTLSizeMake((count + width - 1) / width, 1, 1)
        threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
    [encoder endEncoding];
#if defined(SOKOL_METAL_MACOS)
    if (dest.storageMode == MTLStorageModeManaged) {
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        [blit synchronizeResource:dest];
        [blit endEncoding];
    }
#endif
    sgx_finish_texture_value_commands(commands);
    if (commands.status == MTLCommandBufferStatusCompleted) {
        memcpy(data, dest.contents, count * stride);
    }
    else {
        NSLog(@"[sgx] TEXTUREVALUE readback failed: %@", commands.error);
    }
}

SGX_API_DECL void
sgx_read_pass(sg_pass pass, sg_buffer buffer, void *data, size_t size)
{
    _sg_pass_t *ptr = _sg_lookup_pass(&_sg.pools, pass.id);
    if (ptr) {
        const _sg_image_t *image = _sg_lookup_image(&_sg.pools, ptr->cmn.color_atts[0].image_id.id);
        if (image) {
            sgx_read_image_core(image, buffer, data, size);
        }
    }
}

typedef void (*sgx_read_pass_async_callback)(const void *, size_t, void *);
SGX_API_DECL void
sgx_read_pass_async(sg_pass pass, sg_buffer buffer, sgx_read_pass_async_callback callback, void *opaque)
{
    _sg_pass_t *ptr = _sg_lookup_pass(&_sg.pools, pass.id);
    if (ptr) {
        uint32_t texture_pool_index, buffer_pool_index;
        const _sg_image_t *image_ptr = _sg_lookup_image(&_sg.pools, ptr->cmn.color_atts[0].image_id.id);
        _sg_buffer_t *buffer_ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
        if (image_ptr && buffer_ptr) {
            buffer_pool_index = buffer_ptr->mtl.buf[buffer_ptr->cmn.active_slot];
            if (image_ptr->mtl.depth_tex != _SG_MTL_INVALID_SLOT_INDEX) {
                texture_pool_index = image_ptr->mtl.depth_tex;
            }
            else {
                texture_pool_index = image_ptr->mtl.tex[image_ptr->cmn.active_slot];
            }
            __unsafe_unretained id<MTLBuffer> dest = _sg_mtl_id(buffer_pool_index);
            __unsafe_unretained id<MTLTexture> source = _sg_mtl_id(texture_pool_index);
            if (source && dest) {
                const int width = image_ptr->cmn.width, height = image_ptr->cmn.height;
                fprintf(stderr, "[sgx] read_pass_async: tex=%dx%d fmt=%d buf_size=%zu cur_rot=%d img_active_slot=%d buf_active_slot=%d img_id=%d depth_tex=%u pass_id=%d\n",
                    width, height, (int)source.pixelFormat, (unsigned long)dest.length,
                    (int)_sg.mtl.cur_frame_rotate_index, (int)image_ptr->cmn.active_slot,
                    (int)buffer_ptr->cmn.active_slot, ptr->cmn.color_atts[0].image_id.id,
                    (unsigned)image_ptr->mtl.depth_tex, pass.id);
                /* try to use sokol's existing cmd_buffer first, fall back to separate cmd_buffer */
                id<MTLCommandBuffer> cmd_buffer = _sg.mtl.cmd_buffer;
                if (cmd_buffer) {
                    /* end any active render encoder before creating the blit encoder */
                    if (_sg.mtl.cmd_encoder) {
                        [_sg.mtl.cmd_encoder endEncoding];
                        _sg.mtl.cmd_encoder = nil;
                    }
                    id<MTLBlitCommandEncoder> mtl_blitter = [cmd_buffer blitCommandEncoder];
                    size_t size = dest.length, stride = size / height;
                    if (@available(macOS 10.13, *)) {
                        mtl_blitter.label = @"sgx_read_pass_async";
                    }
                    [mtl_blitter copyFromTexture:source
                                 sourceSlice:0
                                 sourceLevel:0
                                 sourceOrigin:MTLOriginMake(0, 0, 0)
                                 sourceSize:MTLSizeMake(width, height, 1)
                                 toBuffer:dest
                                 destinationOffset:0
                                 destinationBytesPerRow:stride
                                 destinationBytesPerImage:size];
                    [mtl_blitter synchronizeResource:dest];
                    [mtl_blitter endEncoding];
                    _sg.mtl.cmd_encoder = nil;
                    [cmd_buffer addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
                        _SOKOL_UNUSED(buffer);
                        callback(dest.contents, size, opaque);
                    }];
                    fprintf(stderr, "[sgx] read_pass_async: using sokol cmd_buffer (will commit later)\n");
                }
                else {
                    id<MTLCommandBuffer> fallback = [_sg.mtl.cmd_queue commandBuffer];
                    id<MTLBlitCommandEncoder> mtl_blitter = [fallback blitCommandEncoder];
                    size_t size = dest.length, stride = size / height;
                    if (@available(macOS 10.13, *)) {
                        mtl_blitter.label = @"sgx_read_pass_async (fallback)";
                    }
                    [mtl_blitter copyFromTexture:source
                                 sourceSlice:0
                                 sourceLevel:0
                                 sourceOrigin:MTLOriginMake(0, 0, 0)
                                 sourceSize:MTLSizeMake(width, height, 1)
                                 toBuffer:dest
                                 destinationOffset:0
                                 destinationBytesPerRow:stride
                                 destinationBytesPerImage:size];
                    [mtl_blitter synchronizeResource:dest];
                    [mtl_blitter endEncoding];
                    [fallback addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
                        _SOKOL_UNUSED(buffer);
                        callback(dest.contents, size, opaque);
                    }];
                    [fallback commit];
                    fprintf(stderr, "[sgx] read_pass_async: using FALLBACK cmd_buffer (sokol was nil!)\n");
                }
            }
        }
    }
}

SGX_API_DECL void *
sgx_map_buffer(sg_buffer buffer)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    void *address = 0;
    if (ptr) {
        uint32_t pool_index = ptr->mtl.buf[ptr->cmn.active_slot];
        if (pool_index != _SG_MTL_INVALID_SLOT_INDEX) {
            __unsafe_unretained id<MTLBuffer> mtl_buf = _sg_mtl_id(pool_index);
            address = mtl_buf.contents;
        }
    }
    return address;
}

SGX_API_DECL void
sgx_unmap_buffer(sg_buffer buffer, void *address)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (ptr && address) {
        uint32_t pool_index = ptr->mtl.buf[ptr->cmn.active_slot];
        if (pool_index != _SG_MTL_INVALID_SLOT_INDEX) {
            __unsafe_unretained id<MTLBuffer> mtl_buf = _sg_mtl_id(pool_index);
            [mtl_buf didModifyRange:NSMakeRange(0, mtl_buf.length)];
        }
    }
}

SGX_API_DECL void
sgx_insert_marker(const char *text)
{
    if (_sg.mtl.cmd_encoder && text) {
        NSString *label = [[NSString alloc] initWithUTF8String:text];
        [_sg.mtl.cmd_encoder insertDebugSignpost:label];
    }
}

SGX_API_DECL void *
sgx_mtl_cmd_queue(void)
{
    return (__bridge void *) _sg.mtl.cmd_queue;
}
