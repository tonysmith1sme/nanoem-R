#if defined(__MINGW32__)
#include <guiddef.h>
const GUID WKPDID_D3DDebugObjectNameW = { 0x4cca5fd8, 0x921f, 0x42c8, { 0x85, 0x66, 0x70, 0xca, 0xf2, 0xa9, 0xb7, 0x41 } };
#endif

#define SOKOL_IMPL
#define SOKOL_D3D11
#include "./sokol_delegate.c"

#include <d3d11_1.h>
#include <bcrypt.h>

/* The same SRV may appear in several registers with independent sampler states.
 * Keep the image bindings intact for render target hazard checks and resolves. */
typedef struct {
    sg_shader shader;
    ID3D11SamplerState *states[SG_NUM_SHADER_STAGES][SG_MAX_SHADERSTAGE_IMAGES];
    int count[SG_NUM_SHADER_STAGES];
} sgx_shader_samplers;
static sgx_shader_samplers *g_shader_samplers;

static void
sgx_release_shader_samplers(sg_shader shader)
{
    if (!g_shader_samplers || !shader.id) {
        return;
    }
    sgx_shader_samplers *entry = &g_shader_samplers[_sg_slot_index(shader.id)];
    if (entry->shader.id == shader.id) {
        for (int stage = 0; stage < SG_NUM_SHADER_STAGES; ++stage) {
            for (int i = 0; i < entry->count[stage]; ++i) {
                if (entry->states[stage][i]) {
                    _sg_d3d11_Release(entry->states[stage][i]);
                }
            }
        }
        memset(entry, 0, sizeof(*entry));
    }
}

static void
sgx_release_context_samplers(sg_context context)
{
    if (g_shader_samplers) {
        for (int i = 1; i < _sg.pools.shader_pool.size; ++i) {
            if (!context.id || _sg.pools.shaders[i].slot.ctx_id == context.id) {
                sgx_release_shader_samplers(g_shader_samplers[i].shader);
            }
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_set_shader_sampler(sg_shader shader, sg_shader_stage stage, int slot, const sg_image_desc *desc)
{
    if (!g_shader_samplers || !desc || (stage != SG_SHADERSTAGE_VS && stage != SG_SHADERSTAGE_FS) ||
        slot < 0 || slot >= SG_MAX_SHADERSTAGE_IMAGES || !shader.id ||
        sg_query_shader_state(shader) != SG_RESOURCESTATE_VALID) {
        return;
    }
    sgx_shader_samplers *entry = &g_shader_samplers[_sg_slot_index(shader.id)];
    if (entry->shader.id != shader.id) {
        sgx_release_shader_samplers(entry->shader);
        entry->shader = shader;
    }
    const sg_image_desc image = sg_query_image_defaults(desc);
    D3D11_SAMPLER_DESC state = { 0 };
    state.Filter = _sg_d3d11_filter(image.min_filter, image.mag_filter, image.max_anisotropy);
    state.AddressU = _sg_d3d11_address_mode(image.wrap_u);
    state.AddressV = _sg_d3d11_address_mode(image.wrap_v);
    state.AddressW = _sg_d3d11_address_mode(image.wrap_w);
    if (image.border_color == SG_BORDERCOLOR_OPAQUE_WHITE) {
        state.BorderColor[0] = state.BorderColor[1] = state.BorderColor[2] = state.BorderColor[3] = 1.0f;
    }
    else if (image.border_color == SG_BORDERCOLOR_OPAQUE_BLACK) {
        state.BorderColor[3] = 1.0f;
    }
    state.MaxAnisotropy = image.max_anisotropy;
    state.ComparisonFunc = D3D11_COMPARISON_NEVER;
    state.MinLOD = image.min_lod;
    /* D3D9 MIPFILTER=NONE must not pick a coarser level of a shared mip chain. */
    state.MaxLOD = desc->num_mipmaps == 1 ? state.MinLOD : image.max_lod;
    ID3D11SamplerState *sampler = NULL;
    if (FAILED(_sg_d3d11_CreateSamplerState(_sg.d3d11.dev, &state, &sampler))) {
        _SG_ERROR(D3D11_CREATE_SAMPLER_STATE_FAILED);
        return;
    }
    if (entry->states[stage][slot]) {
        _sg_d3d11_Release(entry->states[stage][slot]);
    }
    entry->states[stage][slot] = sampler;
    if (entry->count[stage] <= slot) {
        entry->count[stage] = slot + 1;
    }
}

static void
sgx_apply_shader_samplers(void)
{
    const _sg_pipeline_t *pipeline = _sg.d3d11.cur_pipeline;
    if (!g_shader_samplers || !_sg.bindings_valid || !_sg.next_draw_valid || !pipeline) {
        return;
    }
    const sg_shader shader = pipeline->cmn.shader_id;
    const sgx_shader_samplers *entry = &g_shader_samplers[_sg_slot_index(shader.id)];
    if (entry->shader.id != shader.id) {
        return;
    }
    /* Leave holes and fallback slots on the sampler just bound by sokol. */
    for (int stage = 0; stage < SG_NUM_SHADER_STAGES; ++stage) {
        ID3D11SamplerState *const *states = entry->states[stage];
        for (int i = 0, n = entry->count[stage]; i < n;) {
            if (!states[i]) {
                ++i;
                continue;
            }
            const int first = i++;
            while (i < n && states[i]) {
                ++i;
            }
            if (stage == SG_SHADERSTAGE_VS) {
                _sg_d3d11_VSSetSamplers(_sg.d3d11.ctx, first, i - first, states + first);
            }
            else {
                _sg_d3d11_PSSetSamplers(_sg.d3d11.ctx, first, i - first, states + first);
            }
        }
    }
}

/* Weak handles only. Sokol owns the texture and SRV references for each sampler. */
typedef struct {
    sg_image handle;
    unsigned char digest[32];
} sgx_texture_entry;
static sgx_texture_entry g_textures[256];
static BCRYPT_ALG_HANDLE g_sha256;

/* MME permits a shared color target to be sampled before its optional producer
 * draws. D3D11 does not initialize new allocations, including recycled VRAM. */
static void
sgx_clear_new_color_target(sg_image handle)
{
    const _sg_image_t *image = handle.id ? _sg_lookup_image(&_sg.pools, handle.id) : NULL;
    if (!image || image->slot.state != SG_RESOURCESTATE_VALID || !image->d3d11.tex2d ||
        image->cmn.type != SG_IMAGETYPE_2D) {
        return;
    }
    const FLOAT transparent[4] = { 0, 0, 0, 0 };
    const bool msaa = image->d3d11.texmsaa != NULL;
    ID3D11Resource *target = (ID3D11Resource *) (msaa ? image->d3d11.texmsaa : image->d3d11.tex2d);
    D3D11_RENDER_TARGET_VIEW_DESC view = { 0 };
    view.Format = image->d3d11.format;
    view.ViewDimension = msaa ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
    const int levels = msaa ? 1 : image->cmn.num_mipmaps;
    for (int level = 0; level < levels; ++level) {
        ID3D11RenderTargetView *rtv = NULL;
        view.Texture2D.MipSlice = (UINT) level;
        if (FAILED(_sg_d3d11_CreateRenderTargetView(_sg.d3d11.dev, target, &view, &rtv))) {
            _SG_ERROR(D3D11_CREATE_RTV_FAILED);
            return;
        }
        _sg_d3d11_ClearRenderTargetView(_sg.d3d11.ctx, rtv, transparent);
        _sg_d3d11_Release(rtv);
    }
    if (msaa) {
        /* Only the resolve texture is visible to samplers. It has no RTV bind flag. */
        _sg_d3d11_ResolveSubresource(
            _sg.d3d11.ctx, (ID3D11Resource *) image->d3d11.tex2d, 0, target, 0, image->d3d11.format);
    }
}

static sg_image
sgx_make_shared_texture(const sg_image_desc *desc)
{
    const sg_range *data = &desc->data.subimage[0][0];
    if (desc->render_target) {
        sg_image result = sg_make_image(desc);
        if (!desc->d3d11_texture && !desc->d3d11_shader_resource_view) {
            sgx_clear_new_color_target(result);
        }
        return result;
    }
    if (desc->usage > SG_USAGE_IMMUTABLE || desc->type > SG_IMAGETYPE_2D ||
        desc->num_mipmaps > SG_MAX_MIPMAPS || desc->num_slices > 1 || desc->sample_count > 1 ||
        desc->d3d11_texture || desc->d3d11_shader_resource_view || !data->ptr ||
        data->size < 1024 * 1024 || data->size > UINT32_MAX || !g_sha256) {
        return sg_make_image(desc);
    }
    unsigned char digest[32];
    BCRYPT_HASH_HANDLE hash = NULL;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(g_sha256, &hash, NULL, 0, NULL, 0, 0))) {
        return sg_make_image(desc);
    }
    const int levels = desc->num_mipmaps > 0 ? desc->num_mipmaps : 1;
    bool ok = true;
    for (int level = 0; level < levels && ok; ++level) {
        const sg_range *range = &desc->data.subimage[0][level];
        ok = range->ptr && range->size > 0 && range->size <= UINT32_MAX &&
            BCRYPT_SUCCESS(BCryptHashData(hash, (PUCHAR)range->ptr, (ULONG)range->size, 0));
    }
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0));
    BCryptDestroyHash(hash);
    if (!ok) {
        return sg_make_image(desc);
    }
    sgx_texture_entry *slot = NULL;
    for (size_t i = 0; i < sizeof(g_textures) / sizeof(g_textures[0]); ++i) {
        sgx_texture_entry *entry = &g_textures[i];
        _sg_image_t *image = entry->handle.id ? _sg_lookup_image(&_sg.pools, entry->handle.id) : NULL;
        if (!image) {
            if (!slot) {
                slot = entry;
            }
        }
        else if (image->cmn.width == desc->width && image->cmn.height == desc->height &&
            image->cmn.num_mipmaps == levels && image->cmn.pixel_format == desc->pixel_format &&
            !memcmp(entry->digest, digest, sizeof(digest))) {
            sg_image_desc shared = *desc;
            memset(&shared.data, 0, sizeof(shared.data));
            shared.d3d11_texture = image->d3d11.tex2d;
            shared.d3d11_shader_resource_view = image->d3d11.srv;
            return sg_make_image(&shared);
        }
    }
    sg_image result = sg_make_image(desc);
    if (slot && sg_query_image_state(result) == SG_RESOURCESTATE_VALID) {
        slot->handle = result;
        memcpy(slot->digest, digest, sizeof(digest));
    }
    return result;
}

static ID3DUserDefinedAnnotation *g_annotation = 0;

static wchar_t *
appendSuffix(const char *text, size_t length, const wchar_t *suffix, int *size)
{
    size_t count = length * sizeof(wchar_t);
    size_t actual_size = (count + wcslen(suffix)) * sizeof(wchar_t);
    wchar_t *name = (wchar_t *)malloc(actual_size + sizeof(wchar_t));
    name[MultiByteToWideChar(CP_UTF8, 0, text, length, name, count)] = 0;
    wcscat(name, suffix);
    *size = actual_size;
    return name;
}

// A pass has immutable attachments, so its staging texture stays compatible until destruction.
static sg_pass g_readback_pass;
static ID3D11Texture2D *g_readback_texture;

static void
sgx_release_readback(sg_pass pass)
{
    if (g_readback_texture && g_readback_pass.id == pass.id) {
        g_readback_texture->lpVtbl->Release(g_readback_texture);
        g_readback_texture = NULL;
        g_readback_pass.id = SG_INVALID_ID;
    }
}

static void
sgx_read_image_core(const _sg_image_t *image, sg_pass pass, void *data, size_t size)
{
    if (!image || !data || !size || !image->d3d11.tex2d) {
        return;
    }
    ID3D11Texture2D *src_tex = image->d3d11.tex2d;
    D3D11_TEXTURE2D_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Usage = D3D11_USAGE_STAGING;
    desc.Width = image->cmn.width;
    desc.Format = image->d3d11.format;
    desc.Height = image->cmn.height;
    desc.ArraySize = 1;
    desc.MipLevels = 1;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    ID3D11Texture2D *stg_tex = NULL;
    if (pass.id != SG_INVALID_ID && pass.id == g_readback_pass.id) {
        stg_tex = g_readback_texture;
    }
    else {
        if (pass.id != SG_INVALID_ID) {
            sgx_release_readback(g_readback_pass);
        }
        if (FAILED(_sg.d3d11.dev->lpVtbl->CreateTexture2D(_sg.d3d11.dev, &desc, 0, &stg_tex))) {
            return;
        }
        if (pass.id != SG_INVALID_ID) {
            g_readback_pass = pass;
            g_readback_texture = stg_tex;
        }
    }
    // The source may have more mip levels than the staging texture.
    ID3D11Resource *dst_res = (ID3D11Resource *) stg_tex;
    _sg.d3d11.ctx->lpVtbl->CopySubresourceRegion(_sg.d3d11.ctx, dst_res, 0, 0, 0, 0, (ID3D11Resource *) src_tex, 0, NULL);
    D3D11_MAPPED_SUBRESOURCE src = { 0, 0, 0 };
    if (SUCCEEDED(_sg.d3d11.ctx->lpVtbl->Map(_sg.d3d11.ctx, dst_res, 0, D3D11_MAP_READ, 0, &src))) {
        const size_t pitch = _sg_row_pitch(image->cmn.pixel_format, image->cmn.width, 1);
        const int rows = _sg_num_rows(image->cmn.pixel_format, image->cmn.height);
        // GPU rows may be padded. A float4 destination can also be much
        // larger than the source, so never use its capacity as a copy size.
        for (int y = 0; y < rows && (size_t) y * pitch < size; ++y) {
            const size_t offset = (size_t) y * pitch;
            const size_t bytes = pitch < size - offset ? pitch : size - offset;
            memcpy((uint8_t *) data + offset, (const uint8_t *) src.pData + (size_t) y * src.RowPitch,
                bytes < src.RowPitch ? bytes : src.RowPitch);
        }
        _sg.d3d11.ctx->lpVtbl->Unmap(_sg.d3d11.ctx, dst_res, 0);
    }
    if (pass.id == SG_INVALID_ID) {
        stg_tex->lpVtbl->Release(stg_tex);
    }
}

SGX_API_DECL void APIENTRY
sgx_setup(const sg_desc *desc)
{
    sg_setup(desc);
    g_shader_samplers = (sgx_shader_samplers *) _sg_malloc_clear(
        sizeof(*g_shader_samplers) * _sg.pools.shader_pool.size);
    BCryptOpenAlgorithmProvider(&g_sha256, BCRYPT_SHA256_ALGORITHM, NULL, 0);
}

SGX_API_DECL void APIENTRY
sgx_shutdown(void)
{
    const sg_context all = { SG_INVALID_ID };
    sgx_release_context_samplers(all);
    if (g_shader_samplers) {
        _sg_free(g_shader_samplers);
        g_shader_samplers = NULL;
    }
    sgx_release_readback(g_readback_pass);
    memset(g_textures, 0, sizeof(g_textures));
    if (g_sha256) {
        BCryptCloseAlgorithmProvider(g_sha256, 0);
        g_sha256 = NULL;
    }
    sg_shutdown();
}

SGX_API_DECL void APIENTRY
sgx_label_buffer(sg_buffer buffer, const char *text)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (ptr && text) {
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0), size = count * sizeof(wchar_t);
        wchar_t *name = (wchar_t *) malloc(size);
        if (name) {
            MultiByteToWideChar(CP_UTF8, 0, text, length, name, count);
            ID3D11Buffer *buffer = ptr->d3d11.buf;
            buffer->lpVtbl->SetPrivateData(buffer, &WKPDID_D3DDebugObjectNameW, 0, NULL);
            buffer->lpVtbl->SetPrivateData(buffer, &WKPDID_D3DDebugObjectNameW, size, name);
            free(name);
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_label_image(sg_image image, const char *text)
{
    _sg_image_t *ptr = _sg_lookup_image(&_sg.pools, image.id);
    if (ptr && text) {
        int new_size, length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0), size = count * sizeof(wchar_t);
        wchar_t *name = NULL;
        ID3D11Texture2D *tex2d = ptr->d3d11.tex2d;
        if (tex2d) {
            name = appendSuffix(text, length, L"/Texture2D", &new_size);
            if (name) {
                tex2d->lpVtbl->SetPrivateData(tex2d, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                tex2d->lpVtbl->SetPrivateData(tex2d, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11Texture3D *tex3d = ptr->d3d11.tex3d;
        if (tex3d) {
            name = appendSuffix(text, length, L"/Texture3D", &new_size);
            if (name) {
                tex3d->lpVtbl->SetPrivateData(tex3d, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                tex3d->lpVtbl->SetPrivateData(tex3d, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11Texture2D *texds = ptr->d3d11.texds;
        if (texds) {
            name = appendSuffix(text, length, L"/DepthStencil", &new_size);
            if (name) {
                texds->lpVtbl->SetPrivateData(texds, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                texds->lpVtbl->SetPrivateData(texds, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11Texture2D *texmsaa = ptr->d3d11.texmsaa;
        if (texmsaa) {
            name = appendSuffix(text, length, L"/MSAA", &new_size);
            if (name) {
                texmsaa->lpVtbl->SetPrivateData(texmsaa, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                texmsaa->lpVtbl->SetPrivateData(texmsaa, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11SamplerState *smp = ptr->d3d11.smp;
        if (smp) {
            name = appendSuffix(text, length, L"/SamplerState", &new_size);
            if (name) {
                smp->lpVtbl->SetPrivateData(smp, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                smp->lpVtbl->SetPrivateData(smp, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11ShaderResourceView *srv = ptr->d3d11.srv;
        if (srv) {
            name = appendSuffix(text, length, L"/ShaderResourceView", &new_size);
            if (name) {
                srv->lpVtbl->SetPrivateData(srv, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                srv->lpVtbl->SetPrivateData(srv, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_label_shader(sg_shader shader, const char *text)
{
    _sg_shader_t *ptr = _sg_lookup_shader(&_sg.pools, shader.id);
    if (ptr && text) {
        wchar_t *name = NULL;
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0), size = count * sizeof(wchar_t);
        ID3D11PixelShader *fs = ptr->d3d11.fs;
        if (fs) {
            int new_size;
            name = appendSuffix(text, length, L"/PixelShader", &new_size);
            if (name) {
                fs->lpVtbl->SetPrivateData(fs, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                fs->lpVtbl->SetPrivateData(fs, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11VertexShader *vs = ptr->d3d11.vs;
        if (vs) {
            int new_size;
            name = appendSuffix(text, length, L"/VertexShader", &new_size);
            if (name) {
                vs->lpVtbl->SetPrivateData(vs, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                vs->lpVtbl->SetPrivateData(vs, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        for (int i = 0; i < SG_NUM_SHADER_STAGES; i++) {
            const _sg_shader_stage_t *stage = &ptr->cmn.stage[i];
            _sg_d3d11_shader_stage_t *stage_d3d11 = &ptr->d3d11.stage[i];
            for (int j = 0, num_uniform_blocks = stage->num_uniform_blocks; j < num_uniform_blocks; j++) {
                ID3D11Buffer *buffer = stage_d3d11->cbufs[j];
                if (buffer) {
                    const wchar_t *suffix = i == SG_SHADERSTAGE_VS ? L"/VSConstantBuffer" : L"/PSConstantBuffer";
                    int new_size;
                    name = appendSuffix(text, length,  suffix, &new_size);
                    if (name) {
                        buffer->lpVtbl->SetPrivateData(buffer, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                        buffer->lpVtbl->SetPrivateData(buffer, &WKPDID_D3DDebugObjectNameW, new_size, name);
                        free(name);
                    }
                }
            }
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_label_pass(sg_pass pass, const char *text)
{
    _sg_pass_t *ptr = _sg_lookup_pass(&_sg.pools, pass.id);
    if (ptr && text) {
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0), size = count * sizeof(wchar_t);
        wchar_t *name = (wchar_t *)malloc(size);
        if (name) {
            MultiByteToWideChar(CP_UTF8, 0, text, length, name, count);
            for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; i++) {
                ID3D11RenderTargetView *color_view = ptr->d3d11.color_atts[i].rtv;
                if (color_view) {
                    wchar_t suffix[16];
                    int new_size;
                    swprintf_s(suffix, ARRAYSIZE(suffix), L"/ColorView/%d", i);
                    name = appendSuffix(text, length, suffix, &new_size);
                    if (name) {
                        color_view->lpVtbl->SetPrivateData(color_view, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                        color_view->lpVtbl->SetPrivateData(color_view, &WKPDID_D3DDebugObjectNameW, new_size, name);
                        free(name);
                    }
                }
            }
            ID3D11RenderTargetView *depth_view = ptr->d3d11.ds_att.dsv;
            if (depth_view) {
                int new_size;
                name = appendSuffix(text, length, L"/DepthStencilView", &new_size);
                if (name) {
                    depth_view->lpVtbl->SetPrivateData(depth_view, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                    depth_view->lpVtbl->SetPrivateData(depth_view, &WKPDID_D3DDebugObjectNameW, new_size, name);
                    free(name);
                }
            }
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_label_pipeline(sg_pipeline pipeline, const char *text)
{
    _sg_pipeline_t *ptr = _sg_lookup_pipeline(&_sg.pools, pipeline.id);
    if (ptr && text) {
        wchar_t *name = 0;
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0), size = count * sizeof(wchar_t);
        ID3D11BlendState *bs = ptr->d3d11.bs;
        if (bs) {
            int new_size;
            name = appendSuffix(text, length, L"/BlendState", &new_size);
            if (name) {
                bs->lpVtbl->SetPrivateData(bs, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                bs->lpVtbl->SetPrivateData(bs, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11DepthStencilState *dss = ptr->d3d11.dss;
        if (ptr->d3d11.dss) {
            int new_size;
            name = appendSuffix(text, length, L"/DepthStencilState", &new_size);
            dss->lpVtbl->SetPrivateData(dss, &WKPDID_D3DDebugObjectNameW, 0, NULL);
            dss->lpVtbl->SetPrivateData(dss, &WKPDID_D3DDebugObjectNameW, new_size, name);
            free(name);
        }
        ID3D11InputLayout *il = ptr->d3d11.il;
        if (ptr->d3d11.il) {
            int new_size;
            name = appendSuffix(text, length, L"/InputLayout", &new_size);
            if (name) {
                il->lpVtbl->SetPrivateData(il, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                il->lpVtbl->SetPrivateData(il, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
        ID3D11RasterizerState *rs = ptr->d3d11.rs;
        if (rs) {
            int new_size;
            name = appendSuffix(text, length, L"/RasterizerState", &new_size);
            if (name) {
                rs->lpVtbl->SetPrivateData(rs, &WKPDID_D3DDebugObjectNameW, 0, NULL);
                rs->lpVtbl->SetPrivateData(rs, &WKPDID_D3DDebugObjectNameW, new_size, name);
                free(name);
            }
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_push_group(const char *text)
{
    if (!g_annotation && _sg.d3d11.ctx) {
        _sg.d3d11.ctx->lpVtbl->QueryInterface(_sg.d3d11.ctx, &IID_ID3DUserDefinedAnnotation, &g_annotation);
    }
    if (g_annotation && text) {
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0);
        wchar_t *name = (wchar_t *)malloc((count + 1) * sizeof(wchar_t));
        if (name) {
            name[MultiByteToWideChar(CP_UTF8, 0, text, length, name, count)] = 0;
            g_annotation->lpVtbl->BeginEvent(g_annotation, name);
            sg_push_debug_group(name);
            free(name);
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_pop_group(void)
{
    if (g_annotation) {
        g_annotation->lpVtbl->EndEvent(g_annotation);
        sg_pop_debug_group();
    }
}

SGX_API_DECL void APIENTRY
sgx_read_image(sg_image image, sg_buffer buffer, void *data, size_t size)
{
    _SOKOL_UNUSED(buffer);
    const _sg_image_t *ptr = _sg_lookup_image(&_sg.pools, image.id);
    if (ptr) {
        const sg_pass invalid = { SG_INVALID_ID };
        sgx_read_image_core(ptr, invalid, data, size);
    }
}

SGX_API_DECL void APIENTRY
sgx_read_pass(sg_pass pass, sg_buffer buffer, void *data, size_t size)
{
    _SOKOL_UNUSED(buffer);
    const _sg_pass_t *ptr = _sg_lookup_pass(&_sg.pools, pass.id);
    if (ptr) {
        const _sg_image_t *image = _sg_lookup_image(&_sg.pools, ptr->cmn.color_atts[0].image_id.id);
        sgx_read_image_core(image, pass, data, size);
    }
}

SGX_API_DECL intptr_t
sgx_get_native_pass_handle(sg_pass pass)
{
    _SOKOL_UNUSED(pass);
    return 0;
}

SGX_API_DECL void * APIENTRY
sgx_map_buffer(sg_buffer buffer)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    D3D11_MAPPED_SUBRESOURCE src = { 0, 0, 0 };
    if (ptr) {
        ID3D11Resource *res = NULL;
        ptr->d3d11.buf->lpVtbl->QueryInterface(ptr->d3d11.buf, &IID_ID3D11Resource, (void **) &res);
        _sg.d3d11.ctx->lpVtbl->Map(_sg.d3d11.ctx, res, 0, D3D11_MAP_WRITE_DISCARD, 0, &src);
        res->lpVtbl->Release(res);
    }
    return src.pData;
}

SGX_API_DECL void APIENTRY
sgx_unmap_buffer(sg_buffer buffer, void *address)
{
    _sg_buffer_t *ptr = _sg_lookup_buffer(&_sg.pools, buffer.id);
    if (ptr && address) {
        ID3D11Resource *res = NULL;
        ptr->d3d11.buf->lpVtbl->QueryInterface(ptr->d3d11.buf, &IID_ID3D11Resource, (void**) &res);
        _sg.d3d11.ctx->lpVtbl->Unmap(_sg.d3d11.ctx, res, 0);
        res->lpVtbl->Release(res);
    }
}

SGX_API_DECL void APIENTRY
sgx_insert_marker(const char *text)
{
    if (!g_annotation && _sg.d3d11.ctx) {
        _sg.d3d11.ctx->lpVtbl->QueryInterface(_sg.d3d11.ctx, &IID_ID3DUserDefinedAnnotation, &g_annotation);
    }
    if (g_annotation && text) {
        int length = strlen(text), count = MultiByteToWideChar(CP_UTF8, 0, text, length, 0, 0);
        wchar_t *name = (wchar_t *)malloc((count + 1) * sizeof(wchar_t));
        if (name) {
            name[MultiByteToWideChar(CP_UTF8, 0, text, length, name, count)] = 0;
            g_annotation->lpVtbl->SetMarker(g_annotation, name);
            free(name);
        }
    }
}

SGX_API_DECL void APIENTRY
sgx_bootstrap(void)
{
}
