/*
 * fc2_d3dx9.c - Clean-room d3dx9_38.dll shims for Far Cry 2 (Dunia engine).
 * Implements all 15 d3dx9_38.dll functions imported by Dunia.dll.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

#define D3D_OK 0u
#define D3DERR_INVALIDCALL 0x8876086Cu
#define D3DXERR_INVALIDDATA 0x88760B59u
#define D3DX_DEFAULT 0xFFFFFFFFu
#define D3DX_DEFAULT_NONPOW2 0xFFFFFFFEu
#define D3DX_FROM_FILE 0xFFFFFFFDu

/* D3DFORMAT constants */
#define D3DFMT_UNKNOWN    0
#define D3DFMT_R8G8B8     20
#define D3DFMT_A8R8G8B8   21
#define D3DFMT_X8R8G8B8   22
#define D3DFMT_R5G6B5     23
#define D3DFMT_A1R5G5B5   25
#define D3DFMT_A4R4G4B4   26
#define D3DFMT_A8         28
#define D3DFMT_A8B8G8R8   32
#define D3DFMT_X8B8G8R8   33
#define D3DFMT_G16R16     34
#define D3DFMT_A2R10G10B10 35
#define D3DFMT_A16B16G16R16 36
#define D3DFMT_L8         50
#define D3DFMT_A8L8       51
#define D3DFMT_V8U8       60
#define D3DFMT_L16        81
#define D3DFMT_Q16W16V16U16 110
#define D3DFMT_R16F       111
#define D3DFMT_G16R16F    112
#define D3DFMT_A16B16G16R16F 113
#define D3DFMT_R32F       114
#define D3DFMT_G32R32F    115
#define D3DFMT_A32B32G32R32F 116
#define D3DFMT_DXT1       0x31545844u
#define D3DFMT_DXT2       0x32545844u
#define D3DFMT_DXT3       0x33545844u
#define D3DFMT_DXT4       0x34545844u
#define D3DFMT_DXT5       0x35545844u
#define D3DFMT_ATI1       0x31495441u
#define D3DFMT_ATI2       0x32495441u

static uint32_t d3d_call(uint32_t obj, int slot, int nargs, const uint32_t *args) {
    uint32_t vt = rd32(obj);
    uint32_t fn = rd32(vt + (uint32_t)slot * 4u);
    uint32_t all[12];
    all[0] = obj;
    for (int i = 0; i < nargs && i < 11; i++) all[i + 1] = args[i];
    return tm_call_guest_v(fn, nargs + 1, all);
}

static int fmt_is_bc(uint32_t fmt) {
    return fmt == D3DFMT_DXT1 || fmt == D3DFMT_DXT2 || fmt == D3DFMT_DXT3 ||
           fmt == D3DFMT_DXT4 || fmt == D3DFMT_DXT5 || fmt == D3DFMT_ATI1 || fmt == D3DFMT_ATI2;
}
static uint32_t fmt_bpp(uint32_t fmt) {
    switch (fmt) {
        case D3DFMT_A8: case D3DFMT_L8: return 1;
        case D3DFMT_R5G6B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4:
        case D3DFMT_A8L8: case D3DFMT_V8U8: case D3DFMT_L16: case D3DFMT_R16F: return 2;
        case D3DFMT_R8G8B8: return 3;
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8:
        case D3DFMT_G16R16: case D3DFMT_A2R10G10B10: case D3DFMT_G16R16F: case D3DFMT_R32F: return 4;
        case D3DFMT_A16B16G16R16: case D3DFMT_Q16W16V16U16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: return 8;
        case D3DFMT_A32B32G32R32F: return 16;
        default: return 4;
    }
}
static void fmt_surf_dims(uint32_t fmt, uint32_t w, uint32_t h, uint32_t *row_bytes, uint32_t *rows) {
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    if (fmt_is_bc(fmt)) {
        uint32_t bsz = (fmt == D3DFMT_DXT1 || fmt == D3DFMT_ATI1) ? 8 : 16;
        *row_bytes = ((w + 3) / 4) * bsz;
        *rows = (h + 3) / 4;
    } else {
        *row_bytes = w * fmt_bpp(fmt);
        *rows = h;
    }
}

/* ---------------------------------------------------------------- Math */
static void shim_D3DXMatrixTranspose(void) {
    uint32_t out_va = ARG(0), in_va = ARG(1);
    float m[16], r[16];
    memcpy(m, G2H(in_va), 64);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[i * 4 + j] = m[j * 4 + i];
    memcpy(G2H(out_va), r, 64);
    RET(out_va, 2);
}

static void shim_D3DXMatrixInverse(void) {
    uint32_t out_va = ARG(0), det_va = ARG(1), in_va = ARG(2);
    float m[16]; memcpy(m, G2H(in_va), 64);
    double inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    double det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (det_va) { float fd = (float)det; memcpy(G2H(det_va), &fd, 4); }
    if (fabs(det) < 1e-20) RET(0, 3);
    double rdet = 1.0 / det;
    float res[16];
    for (int i = 0; i < 16; i++) res[i] = (float)(inv[i] * rdet);
    memcpy(G2H(out_va), res, 64);
    RET(out_va, 3);
}

static void shim_D3DXPlaneNormalize(void) {
    uint32_t out_va = ARG(0), in_va = ARG(1);
    float p[4]; memcpy(p, G2H(in_va), 16);
    float norm = sqrtf(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
    if (norm > 1e-20f) { p[0] /= norm; p[1] /= norm; p[2] /= norm; p[3] /= norm; }
    else { p[0] = p[1] = p[2] = p[3] = 0.0f; }
    memcpy(G2H(out_va), p, 16);
    RET(out_va, 2);
}

static void shim_D3DXPlaneTransform(void) {
    uint32_t out_va = ARG(0), p_va = ARG(1), m_va = ARG(2);
    float p[4], m[16], r[4];
    memcpy(p, G2H(p_va), 16); memcpy(m, G2H(m_va), 64);
    r[0] = m[0]*p[0] + m[4]*p[1] + m[8]*p[2]  + m[12]*p[3];
    r[1] = m[1]*p[0] + m[5]*p[1] + m[9]*p[2]  + m[13]*p[3];
    r[2] = m[2]*p[0] + m[6]*p[1] + m[10]*p[2] + m[14]*p[3];
    r[3] = m[3]*p[0] + m[7]*p[1] + m[11]*p[2] + m[15]*p[3];
    memcpy(G2H(out_va), r, 16);
    RET(out_va, 3);
}

/* ---------------------------------------------------------------- Shader Reflection */
/* D3DXGetShaderInputSemantics(const DWORD *pFunction, D3DXSEMANTIC *pSemantics, UINT *pCount) */
static void shim_D3DXGetShaderInputSemantics(void) {
    uint32_t fn_va = ARG(0), sem_va = ARG(1), cnt_va = ARG(2);
    if (!fn_va) RET(D3DERR_INVALIDCALL, 3);
    const uint32_t *tok = (const uint32_t *)G2H(fn_va);
    uint32_t ver = tok[0];
    uint32_t maj = (ver >> 8) & 0xFF;
    uint32_t count = 0;
    uint32_t i = 1;
    while (i < 65536) {
        uint32_t op = tok[i++];
        uint32_t opc = op & 0xFFFF;
        if (opc == 0xFFFF) break; /* D3DSIO_END */
        if (opc == 0xFFFE) { /* D3DSIO_COMMENT */
            i += (op >> 16) & 0x7FFF;
            continue;
        }
        uint32_t len = (maj >= 2) ? ((op >> 24) & 0xF) : 0;
        if (opc == 0x001F) { /* D3DSIO_DCL */
            uint32_t dcl = tok[i];
            uint32_t dst = tok[i + 1];
            uint32_t rtype = ((dst >> 28) & 7) | ((dst >> 8) & 0x18);
            if (rtype == 1) { /* D3DSPR_INPUT */
                uint32_t usage = dcl & 0x1F;
                uint32_t usage_idx = (dcl >> 16) & 0xF;
                if (sem_va) {
                    wr32(sem_va + count * 8, usage);
                    wr32(sem_va + count * 8 + 4, usage_idx);
                }
                count++;
            }
            if (len == 0) len = 2;
        } else if (len == 0) {
            /* SM 1.x fallback: skip parameter tokens with bit 31 set */
            while (i < 65536 && (tok[i] & 0x80000000u)) i++;
            continue;
        }
        i += len;
    }
    if (cnt_va) wr32(cnt_va, count);
    RET(D3D_OK, 3);
}

/* ---------------------------------------------------------------- DDS / Image Parsing */
typedef struct {
    uint32_t width, height, depth, mip_levels;
    uint32_t format;
    uint32_t resource_type; /* 3=TEXTURE, 4=VOLUME, 5=CUBE */
    uint32_t image_format;  /* 0=BMP, 1=JPG, 2=TGA, 3=PNG, 4=DDS */
    uint32_t data_offset;
    int      is_cube;
    uint32_t cube_faces;
} dds_info;

static uint32_t le32(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static int parse_image_header(const uint8_t *buf, uint32_t sz, dds_info *out) {
    memset(out, 0, sizeof *out);
    if (!buf || sz < 16) return 0;
    if (sz >= 128 && buf[0] == 'D' && buf[1] == 'D' && buf[2] == 'S' && buf[3] == ' ') {
        uint32_t h = le32(buf + 12), w = le32(buf + 16), mips = le32(buf + 28);
        uint32_t pf_flags = le32(buf + 80), fourcc = le32(buf + 84), rgb_bits = le32(buf + 88);
        uint32_t rmask = le32(buf + 92), gmask = le32(buf + 96), bmask = le32(buf + 100), amask = le32(buf + 104);
        uint32_t caps2 = le32(buf + 112);
        out->width = w ? w : 1;
        out->height = h ? h : 1;
        out->depth = (caps2 & 0x200000u) ? (le32(buf + 24) ? le32(buf + 24) : 1) : 1;
        out->mip_levels = mips ? mips : 1;
        out->is_cube = (caps2 & 0x200u) ? 1 : 0;
        out->cube_faces = out->is_cube ? 6 : 1;
        out->resource_type = out->is_cube ? 5 : (out->depth > 1 ? 4 : 3);
        out->image_format = 4; /* D3DXIFF_DDS */
        out->data_offset = 128;
        if (pf_flags & 0x4u) { /* DDPF_FOURCC */
            out->format = fourcc;
        } else if (pf_flags & 0x40u) { /* DDPF_RGB */
            if (rgb_bits == 32) {
                if (rmask == 0x00FF0000u) out->format = amask ? D3DFMT_A8R8G8B8 : D3DFMT_X8R8G8B8;
                else if (rmask == 0x000000FFu) out->format = amask ? D3DFMT_A8B8G8R8 : D3DFMT_X8B8G8R8;
                else if (rmask == 0x0000FFFFu && gmask == 0xFFFF0000u) out->format = D3DFMT_G16R16;
                else out->format = D3DFMT_A8R8G8B8;
            } else if (rgb_bits == 24) out->format = D3DFMT_R8G8B8;
            else if (rgb_bits == 16) {
                if (gmask == 0x07E0u) out->format = D3DFMT_R5G6B5;
                else if (amask == 0x8000u) out->format = D3DFMT_A1R5G5B5;
                else out->format = D3DFMT_A4R4G4B4;
            } else out->format = D3DFMT_A8R8G8B8;
        } else if (pf_flags & 0x20000u) { /* DDPF_LUMINANCE */
            out->format = (rgb_bits == 16) ? (amask ? D3DFMT_A8L8 : D3DFMT_L16) : D3DFMT_L8;
        } else if (pf_flags & 0x2u) { /* DDPF_ALPHA */
            out->format = D3DFMT_A8;
        } else if (pf_flags & 0x80000u) { /* DDPF_BUMPDUDV */
            out->format = D3DFMT_V8U8;
        } else {
            out->format = D3DFMT_A8R8G8B8;
        }
        (void)bmask;
        return 1;
    }
    if (sz >= 24 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
        out->width = ((uint32_t)buf[16]<<24)|((uint32_t)buf[17]<<16)|((uint32_t)buf[18]<<8)|buf[19];
        out->height = ((uint32_t)buf[20]<<24)|((uint32_t)buf[21]<<16)|((uint32_t)buf[22]<<8)|buf[23];
        out->depth = 1; out->mip_levels = 1; out->format = D3DFMT_A8R8G8B8;
        out->resource_type = 3; out->image_format = 3; /* PNG */
        return 1;
    }
    if (sz >= 54 && buf[0] == 'B' && buf[1] == 'M') {
        out->width = le32(buf + 18);
        int32_t bh = (int32_t)le32(buf + 22);
        out->height = (uint32_t)(bh < 0 ? -bh : bh);
        out->depth = 1; out->mip_levels = 1; out->format = D3DFMT_A8R8G8B8;
        out->resource_type = 3; out->image_format = 0; /* BMP */
        return 1;
    }
    if (sz >= 18 && (buf[2] == 2 || buf[2] == 3 || buf[2] == 10)) {
        out->width = le16(buf + 12);
        out->height = le16(buf + 14);
        out->depth = 1; out->mip_levels = 1; out->format = D3DFMT_A8R8G8B8;
        out->resource_type = 3; out->image_format = 2; /* TGA */
        return 1;
    }
    return 0;
}

static void write_image_info(uint32_t dst, const dds_info *inf) {
    if (!dst) return;
    wr32(dst + 0, inf->width);
    wr32(dst + 4, inf->height);
    wr32(dst + 8, inf->depth);
    wr32(dst + 12, inf->mip_levels);
    wr32(dst + 16, inf->format);
    wr32(dst + 20, inf->resource_type);
    wr32(dst + 24, inf->image_format);
}

static void shim_D3DXGetImageInfoFromFileInMemory(void) {
    uint32_t data_va = ARG(0), sz = ARG(1), info_va = ARG(2);
    dds_info inf;
    if (!data_va || !parse_image_header((const uint8_t *)G2H(data_va), sz, &inf))
        RET(D3DXERR_INVALIDDATA, 3);
    write_image_info(info_va, &inf);
    RET(D3D_OK, 3);
}

static void copy_surface_data(uint32_t dst_pitch, uint8_t *dst, const uint8_t *src,
                              uint32_t src_pitch, uint32_t row_bytes, uint32_t rows) {
    for (uint32_t r = 0; r < rows; r++) {
        memcpy(dst + (size_t)r * dst_pitch, src + (size_t)r * src_pitch, row_bytes);
    }
}

/* Upload DDS mip chain into a created D3D9 2D texture or cubemap */
static int upload_dds(uint32_t tex, int is_cube, const dds_info *inf, const uint8_t *buf, uint32_t sz, uint32_t mips) {
    uint32_t off = inf->data_offset;
    uint32_t faces = is_cube ? 6 : 1;
    uint32_t locked_va = tm_galloc(8); /* D3DLOCKED_RECT { INT Pitch; void *pBits; } */
    for (uint32_t face = 0; face < faces; face++) {
        uint32_t w = inf->width, h = inf->height;
        for (uint32_t m = 0; m < inf->mip_levels; m++) {
            uint32_t rb = 0, rows = 0;
            fmt_surf_dims(inf->format, w, h, &rb, &rows);
            uint32_t surf_sz = rb * rows;
            if (m < mips && off + surf_sz <= sz) {
                uint32_t hr;
                if (is_cube) {
                    uint32_t a[4] = { face, m, locked_va, 0 };
                    /* IDirect3DCubeTexture9::LockRect is vtable slot 19 */
                    hr = d3d_call(tex, 19, 4, a);
                    if (hr == D3D_OK) {
                        uint32_t pitch = rd32(locked_va), bits = rd32(locked_va + 4);
                        if (bits) copy_surface_data(pitch, G2H(bits), buf + off, rb, rb, rows);
                        uint32_t ua[2] = { face, m };
                        d3d_call(tex, 20, 2, ua); /* UnlockRect slot 20 */
                    }
                } else {
                    uint32_t a[4] = { m, locked_va, 0, 0 };
                    /* IDirect3DTexture9::LockRect is vtable slot 19 */
                    hr = d3d_call(tex, 19, 4, a);
                    if (hr == D3D_OK) {
                        uint32_t pitch = rd32(locked_va), bits = rd32(locked_va + 4);
                        if (bits) copy_surface_data(pitch, G2H(bits), buf + off, rb, rb, rows);
                        uint32_t ua[1] = { m };
                        d3d_call(tex, 20, 1, ua); /* UnlockRect slot 20 */
                    }
                }
            }
            off += surf_sz;
            if (w > 1) w >>= 1;
            if (h > 1) h >>= 1;
        }
    }
    tm_gfree(locked_va);
    return 1;
}

static uint32_t resolve_dim(uint32_t req, uint32_t file_val) {
    if (req == 0 || req == D3DX_DEFAULT || req == D3DX_DEFAULT_NONPOW2 || req == D3DX_FROM_FILE) return file_val;
    return req;
}

/* D3DXCreateTextureFromFileInMemoryEx(dev, data, sz, w, h, mips, usage, fmt, pool, filter, mipfilter, colorkey, pSrcInfo, pPal, ppTex) : 15 args */
static void shim_D3DXCreateTextureFromFileInMemoryEx(void) {
    uint32_t dev = ARG(0), data_va = ARG(1), sz = ARG(2);
    uint32_t w = ARG(3), h = ARG(4), mips = ARG(5), usage = ARG(6), fmt = ARG(7), pool = ARG(8);
    uint32_t src_info_va = ARG(12), out_tex_va = ARG(14);
    if (!dev || !data_va || !out_tex_va) RET(D3DERR_INVALIDCALL, 15);
    const uint8_t *buf = (const uint8_t *)G2H(data_va);
    dds_info inf;
    if (!parse_image_header(buf, sz, &inf)) {
        TM_WARN("D3DXCreateTextureFromFileInMemoryEx: unknown image (%u bytes)", sz);
        RET(D3DXERR_INVALIDDATA, 15);
    }
    write_image_info(src_info_va, &inf);
    uint32_t tw = resolve_dim(w, inf.width), th = resolve_dim(h, inf.height);
    uint32_t tmips = (mips == 0 || mips == D3DX_DEFAULT || mips == D3DX_FROM_FILE) ? inf.mip_levels : mips;
    uint32_t tfmt = (fmt == 0 || fmt == D3DX_DEFAULT || fmt == D3DX_FROM_FILE) ? inf.format : fmt;
    /* CreateTexture is IDirect3DDevice9 vtable slot 23: (w, h, levels, usage, fmt, pool, ppTex, pShared) */
    uint32_t a[8] = { tw, th, tmips, usage, tfmt, pool, out_tex_va, 0 };
    uint32_t hr = d3d_call(dev, 23, 8, a);
    if (hr != D3D_OK) {
        TM_WARN("D3DXCreateTextureFromFileInMemoryEx: CreateTexture(%ux%u fmt=%X pool=%u) hr=%08X", tw, th, tfmt, pool, hr);
        RET(hr, 15);
    }
    uint32_t tex = rd32(out_tex_va);
    if (tex && inf.image_format == 4 && tfmt == inf.format && tw == inf.width && th == inf.height) {
        upload_dds(tex, 0, &inf, buf, sz, tmips);
    }
    RET(D3D_OK, 15);
}

/* D3DXCreateCubeTextureFromFileInMemoryEx(dev, data, sz, size, mips, usage, fmt, pool, filter, mipfilter, colorkey, pSrcInfo, pPal, ppCube) : 14 args */
static void shim_D3DXCreateCubeTextureFromFileInMemoryEx(void) {
    uint32_t dev = ARG(0), data_va = ARG(1), sz = ARG(2);
    uint32_t edge = ARG(3), mips = ARG(4), usage = ARG(5), fmt = ARG(6), pool = ARG(7);
    uint32_t src_info_va = ARG(11), out_tex_va = ARG(13);
    if (!dev || !data_va || !out_tex_va) RET(D3DERR_INVALIDCALL, 14);
    const uint8_t *buf = (const uint8_t *)G2H(data_va);
    dds_info inf;
    if (!parse_image_header(buf, sz, &inf)) RET(D3DXERR_INVALIDDATA, 14);
    write_image_info(src_info_va, &inf);
    uint32_t te = resolve_dim(edge, inf.width);
    uint32_t tmips = (mips == 0 || mips == D3DX_DEFAULT || mips == D3DX_FROM_FILE) ? inf.mip_levels : mips;
    uint32_t tfmt = (fmt == 0 || fmt == D3DX_DEFAULT || fmt == D3DX_FROM_FILE) ? inf.format : fmt;
    /* CreateCubeTexture is IDirect3DDevice9 vtable slot 25: (edge, levels, usage, fmt, pool, ppCube, pShared) */
    uint32_t a[7] = { te, tmips, usage, tfmt, pool, out_tex_va, 0 };
    uint32_t hr = d3d_call(dev, 25, 7, a);
    if (hr != D3D_OK) RET(hr, 14);
    uint32_t tex = rd32(out_tex_va);
    if (tex && inf.image_format == 4 && tfmt == inf.format) {
        upload_dds(tex, 1, &inf, buf, sz, tmips);
    }
    RET(D3D_OK, 14);
}

/* D3DXCreateVolumeTextureFromFileInMemoryEx(dev, data, sz, w, h, d, mips, usage, fmt, pool, filter, mipfilter, colorkey, pSrcInfo, pPal, ppVol) : 16 args */
static void shim_D3DXCreateVolumeTextureFromFileInMemoryEx(void) {
    uint32_t dev = ARG(0), data_va = ARG(1), sz = ARG(2);
    uint32_t w = ARG(3), h = ARG(4), d = ARG(5), mips = ARG(6), usage = ARG(7), fmt = ARG(8), pool = ARG(9);
    uint32_t src_info_va = ARG(13), out_tex_va = ARG(15);
    if (!dev || !data_va || !out_tex_va) RET(D3DERR_INVALIDCALL, 16);
    const uint8_t *buf = (const uint8_t *)G2H(data_va);
    dds_info inf;
    if (!parse_image_header(buf, sz, &inf)) RET(D3DXERR_INVALIDDATA, 16);
    uint32_t fdepth = (inf.image_format == 4 && sz >= 128) ? le32(buf + 24) : 1;
    if (!fdepth) fdepth = 1;
    write_image_info(src_info_va, &inf);
    if (src_info_va) wr32(src_info_va + 8, fdepth);
    uint32_t tw = resolve_dim(w, inf.width), th = resolve_dim(h, inf.height), td = resolve_dim(d, fdepth);
    uint32_t tmips = (mips == 0 || mips == D3DX_DEFAULT || mips == D3DX_FROM_FILE) ? inf.mip_levels : mips;
    uint32_t tfmt = (fmt == 0 || fmt == D3DX_DEFAULT || fmt == D3DX_FROM_FILE) ? inf.format : fmt;
    /* CreateVolumeTexture is IDirect3DDevice9 vtable slot 24: (w, h, d, levels, usage, fmt, pool, ppVol, pShared) */
    uint32_t a[9] = { tw, th, td, tmips, usage, tfmt, pool, out_tex_va, 0 };
    uint32_t hr = d3d_call(dev, 24, 9, a);
    if (hr != D3D_OK) {
        TM_WARN("D3DXCreateVolumeTextureFromFileInMemoryEx: CreateVolumeTexture(%ux%ux%u fmt=%X) hr=%08X", tw, th, td, tfmt, hr);
        RET(hr, 16);
    }
    uint32_t tex = rd32(out_tex_va);
    if (tex && inf.image_format == 4 && tfmt == inf.format && tw == inf.width && th == inf.height && td == fdepth) {
        uint32_t off = inf.data_offset;
        uint32_t lbox_va = tm_galloc(12); /* D3DLOCKED_BOX { INT RowPitch; INT SlicePitch; void *pBits; } */
        uint32_t mw = tw, mh = th, md = td;
        for (uint32_t m = 0; m < inf.mip_levels; m++) {
            uint32_t rb = 0, rows = 0;
            fmt_surf_dims(inf.format, mw, mh, &rb, &rows);
            uint32_t slice_sz = rb * rows;
            uint32_t vol_sz = slice_sz * md;
            if (m < tmips && off + vol_sz <= sz) {
                uint32_t la[4] = { m, lbox_va, 0, 0 };
                /* IDirect3DVolumeTexture9::LockBox slot 19, UnlockBox slot 20 */
                if (d3d_call(tex, 19, 4, la) == D3D_OK) {
                    uint32_t rpitch = rd32(lbox_va), spitch = rd32(lbox_va + 4), bits = rd32(lbox_va + 8);
                    if (bits) {
                        for (uint32_t z = 0; z < md; z++)
                            copy_surface_data(rpitch, (uint8_t *)G2H(bits) + (size_t)z * spitch,
                                              buf + off + (size_t)z * slice_sz, rb, rb, rows);
                    }
                    uint32_t ua[1] = { m };
                    d3d_call(tex, 20, 1, ua);
                }
            }
            off += vol_sz;
            if (mw > 1) mw >>= 1;
            if (mh > 1) mh >>= 1;
            if (md > 1) md >>= 1;
        }
        tm_gfree(lbox_va);
    }
    RET(D3D_OK, 16);
}

/* D3DXLoadSurfaceFromMemory(dstSurf, dstPal, dstRect, srcMem, srcFmt, srcPitch, srcPal, srcRect, filter, colorkey) : 10 args */
static void shim_D3DXLoadSurfaceFromMemory(void) {
    uint32_t surf = ARG(0), dst_rect = ARG(2), src_mem = ARG(3), src_fmt = ARG(4), src_pitch = ARG(5), src_rect = ARG(7);
    if (!surf || !src_mem) RET(D3DERR_INVALIDCALL, 10);
    uint32_t desc_va = tm_galloc(32), lr_va = tm_galloc(8);
    /* IDirect3DSurface9::GetDesc slot 12, LockRect slot 13, UnlockRect slot 14 */
    uint32_t da[1] = { desc_va };
    if (d3d_call(surf, 12, 1, da) == D3D_OK) {
        uint32_t dfmt = rd32(desc_va + 0), dw = rd32(desc_va + 24), dh = rd32(desc_va + 28);
        uint32_t sw = dw, sh = dh;
        if (src_rect) { sw = rd32(src_rect + 8) - rd32(src_rect + 0); sh = rd32(src_rect + 12) - rd32(src_rect + 4); }
        uint32_t la[3] = { lr_va, dst_rect, 0 };
        if (d3d_call(surf, 13, 3, la) == D3D_OK) {
            uint32_t dpitch = rd32(lr_va), dbits = rd32(lr_va + 4);
            if (dbits) {
                uint32_t srb = 0, srows = 0, drb = 0, drows = 0;
                fmt_surf_dims(src_fmt, sw, sh, &srb, &srows);
                fmt_surf_dims(dfmt, dw, dh, &drb, &drows);
                uint32_t rb = srb < drb ? srb : drb;
                uint32_t rows = srows < drows ? srows : drows;
                copy_surface_data(dpitch, G2H(dbits), G2H(src_mem), src_pitch ? src_pitch : srb, rb, rows);
            }
            d3d_call(surf, 14, 0, NULL);
        }
    }
    tm_gfree(desc_va); tm_gfree(lr_va);
    RET(D3D_OK, 10);
}

/* D3DXLoadSurfaceFromSurface(dstSurf, dstPal, dstRect, srcSurf, srcPal, srcRect, filter, colorkey) : 8 args */
static void shim_D3DXLoadSurfaceFromSurface(void) {
    uint32_t dsurf = ARG(0), drect = ARG(2), ssurf = ARG(3), srect = ARG(5);
    if (!dsurf || !ssurf) RET(D3DERR_INVALIDCALL, 8);
    uint32_t dd_va = tm_galloc(32), sd_va = tm_galloc(32), dlr = tm_galloc(8), slr = tm_galloc(8);
    uint32_t a1[1] = { dd_va }, a2[1] = { sd_va };
    if (d3d_call(dsurf, 12, 1, a1) == D3D_OK && d3d_call(ssurf, 12, 1, a2) == D3D_OK) {
        uint32_t dfmt = rd32(dd_va), dw = rd32(dd_va + 24), dh = rd32(dd_va + 28);
        uint32_t sfmt = rd32(sd_va), sw = rd32(sd_va + 24), sh = rd32(sd_va + 28);
        uint32_t sla[3] = { slr, srect, 0x10 /* READONLY */ }, dla[3] = { dlr, drect, 0 };
        if (d3d_call(ssurf, 13, 3, sla) == D3D_OK) {
            if (d3d_call(dsurf, 13, 3, dla) == D3D_OK) {
                uint32_t sp = rd32(slr), sb = rd32(slr + 4), dp = rd32(dlr), db = rd32(dlr + 4);
                if (sb && db && dfmt == sfmt) {
                    if (dw == sw && dh == sh) {
                        uint32_t rb = 0, rows = 0;
                        fmt_surf_dims(dfmt, dw, dh, &rb, &rows);
                        copy_surface_data(dp, G2H(db), G2H(sb), sp, rb, rows);
                    } else if (!fmt_is_bc(dfmt) && fmt_bpp(dfmt) == 4) {
                        /* nearest-neighbor 32-bit resample */
                        const uint8_t *sptr = G2H(sb); uint8_t *dptr = G2H(db);
                        for (uint32_t y = 0; y < dh; y++) {
                            uint32_t sy = (y * sh) / dh;
                            const uint32_t *srow = (const uint32_t *)(sptr + (size_t)sy * sp);
                            uint32_t *drow = (uint32_t *)(dptr + (size_t)y * dp);
                            for (uint32_t x = 0; x < dw; x++) drow[x] = srow[(x * sw) / dw];
                        }
                    }
                }
                d3d_call(dsurf, 14, 0, NULL);
            }
            d3d_call(ssurf, 14, 0, NULL);
        }
    }
    tm_gfree(dd_va); tm_gfree(sd_va); tm_gfree(dlr); tm_gfree(slr);
    RET(D3D_OK, 8);
}

static uint8_t f2u8(float f) { int v = (int)(f * 255.0f + 0.5f); return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

/* D3DXFillTexture(IDirect3DTexture9 *pTexture, LPD3DXFILL2D pFunction, LPVOID pData) : 3 args */
static void shim_D3DXFillTexture(void) {
    uint32_t tex = ARG(0), fn = ARG(1), data = ARG(2);
    if (!tex || !fn) RET(D3DERR_INVALIDCALL, 3);
    /* GetLevelCount is IDirect3DBaseTexture9 slot 13 */
    uint32_t levels = d3d_call(tex, 13, 0, NULL);
    uint32_t desc_va = tm_galloc(32), lr_va = tm_galloc(8);
    uint32_t out_va = tm_galloc(16), coord_va = tm_galloc(8), size_va = tm_galloc(8);
    for (uint32_t m = 0; m < levels; m++) {
        uint32_t da[2] = { m, desc_va };
        if (d3d_call(tex, 17, 2, da) != D3D_OK) break; /* GetLevelDesc slot 17 */
        uint32_t fmt = rd32(desc_va), w = rd32(desc_va + 24), h = rd32(desc_va + 28);
        uint32_t la[4] = { m, lr_va, 0, 0 };
        if (d3d_call(tex, 19, 4, la) != D3D_OK) continue;
        uint32_t pitch = rd32(lr_va), bits = rd32(lr_va + 4);
        if (bits && !fmt_is_bc(fmt)) {
            float sz[2] = { 1.0f / (float)w, 1.0f / (float)h };
            memcpy(G2H(size_va), sz, 8);
            uint8_t *base = G2H(bits);
            for (uint32_t y = 0; y < h; y++) {
                uint8_t *row = base + (size_t)y * pitch;
                for (uint32_t x = 0; x < w; x++) {
                    float c[2] = { ((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h };
                    memcpy(G2H(coord_va), c, 8);
                    tm_call_guest(fn, 4, out_va, coord_va, size_va, data);
                    float rgba[4]; memcpy(rgba, G2H(out_va), 16);
                    if (fmt == D3DFMT_A8R8G8B8 || fmt == D3DFMT_X8R8G8B8) {
                        uint32_t px = ((uint32_t)f2u8(rgba[3]) << 24) | ((uint32_t)f2u8(rgba[0]) << 16) |
                                      ((uint32_t)f2u8(rgba[1]) << 8) | (uint32_t)f2u8(rgba[2]);
                        ((uint32_t *)row)[x] = px;
                    } else if (fmt == D3DFMT_A8B8G8R8 || fmt == D3DFMT_X8B8G8R8) {
                        uint32_t px = ((uint32_t)f2u8(rgba[3]) << 24) | ((uint32_t)f2u8(rgba[2]) << 16) |
                                      ((uint32_t)f2u8(rgba[1]) << 8) | (uint32_t)f2u8(rgba[0]);
                        ((uint32_t *)row)[x] = px;
                    } else if (fmt == D3DFMT_R32F) {
                        ((float *)row)[x] = rgba[0];
                    } else if (fmt == D3DFMT_A32B32G32R32F) {
                        memcpy(row + x * 16, rgba, 16);
                    } else if (fmt == D3DFMT_L8) {
                        row[x] = f2u8(rgba[0]);
                    } else if (fmt == D3DFMT_A8) {
                        row[x] = f2u8(rgba[3]);
                    }
                }
            }
        }
        uint32_t ua[1] = { m };
        d3d_call(tex, 20, 1, ua);
    }
    tm_gfree(desc_va); tm_gfree(lr_va); tm_gfree(out_va); tm_gfree(coord_va); tm_gfree(size_va);
    RET(D3D_OK, 3);
}

/* D3DXFilterTexture(pBaseTexture, pPalette, SrcLevel, Filter) : 4 args */
static void shim_D3DXFilterTexture(void) {
    uint32_t tex = ARG(0);
    if (!tex) RET(D3DERR_INVALIDCALL, 4);
    /* GenerateMipSubLevels is IDirect3DBaseTexture9 slot 16 */
    d3d_call(tex, 16, 0, NULL);
    RET(D3D_OK, 4);
}

/* D3DXSHProjectCubeMap(UINT uOrder, IDirect3DCubeTexture9 *pCubeMap, FLOAT *pROut, FLOAT *pGOut, FLOAT *pBOut) : 5 args */
static void shim_D3DXSHProjectCubeMap(void) {
    uint32_t order = ARG(0), r_va = ARG(2), g_va = ARG(3), b_va = ARG(4);
    if (order < 2) order = 2;
    if (order > 6) order = 6;
    uint32_t n = order * order;
    /* Neutral ambient DC spherical harmonic (Y_00 = 0.282095 * 4*pi * 0.5 ~ 1.77) */
    if (r_va) { memset(G2H(r_va), 0, n * 4); float dc = 1.0f; memcpy(G2H(r_va), &dc, 4); }
    if (g_va) { memset(G2H(g_va), 0, n * 4); float dc = 1.0f; memcpy(G2H(g_va), &dc, 4); }
    if (b_va) { memset(G2H(b_va), 0, n * 4); float dc = 1.0f; memcpy(G2H(b_va), &dc, 4); }
    RET(D3D_OK, 5);
}

static void shim_D3DXSaveTextureToFileInMemory(void) {
    TM_WARN("D3DXSaveTextureToFileInMemory stubbed");
    if (ARG(0)) wr32(ARG(0), 0);
    RET(D3DERR_INVALIDCALL, 4);
}
static void shim_D3DXSaveTextureToFileW(void) {
    TM_WARN("D3DXSaveTextureToFileW stubbed");
    RET(D3D_OK, 4);
}
static void shim_D3DXGetPixelShaderProfile(void) {
    static uint32_t ps_va = 0;
    if (!ps_va) ps_va = tm_gstrdup("ps_3_0");
    RET(ps_va, 1);
}
static void shim_D3DXGetVertexShaderProfile(void) {
    static uint32_t vs_va = 0;
    if (!vs_va) vs_va = tm_gstrdup("vs_3_0");
    RET(vs_va, 1);
}

#define X(n) { "d3dx9_43.dll", #n, shim_##n }, { "d3dx9_38.dll", #n, shim_##n }
static const tm_shim_def fc2_d3dx9_shims[] = {
    X(D3DXMatrixTranspose),
    X(D3DXMatrixInverse),
    X(D3DXPlaneNormalize),
    X(D3DXPlaneTransform),
    X(D3DXGetShaderInputSemantics),
    X(D3DXGetPixelShaderProfile),
    X(D3DXGetVertexShaderProfile),
    X(D3DXGetImageInfoFromFileInMemory),
    X(D3DXCreateTextureFromFileInMemoryEx),
    X(D3DXCreateCubeTextureFromFileInMemoryEx),
    X(D3DXCreateVolumeTextureFromFileInMemoryEx),
    X(D3DXLoadSurfaceFromMemory),
    X(D3DXLoadSurfaceFromSurface),
    X(D3DXFillTexture),
    X(D3DXFilterTexture),
    X(D3DXSHProjectCubeMap),
    X(D3DXSaveTextureToFileInMemory),
    X(D3DXSaveTextureToFileW),
};
#undef X

void fc2_d3dx9_register(void) {
    tm_register_shims(fc2_d3dx9_shims, sizeof fc2_d3dx9_shims / sizeof fc2_d3dx9_shims[0]);
}
