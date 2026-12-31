// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only firmware loader for NT01 remote processors (ADSP / ADSP DTB).
// Supports:
//   - "modem:NAME": reads split NAME.b00 (or NAME.mdt) + NAME.bNN from /image
//     on the device's own modem_a (fallback modem_b) FAT partition via ShengUfs.
//   - Any absolute VFS path (e.g. /private/var/firmware/qcom/sm8650/nt01/adsp.mbn).
// Zero weak symbols; compiled in NT01_CPP_SOURCES for clean XNU/IOKit headers.
#include <IOKit/IOLib.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/kauth.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <sys/vnode_if.h>
#include <string.h>
#include "FatVolume.h"
#include "QcomMdt.h"

extern "C" {
int native_ufs_part_find(const char *name, uint32_t *lun, uint64_t *first, uint64_t *blocks);
int native_ufs_part_read(uint32_t lun, uint64_t lba, uint32_t blocks, void *dst);

int nt01_fw_open(const char *path, void **handle, uint64_t *size);
int nt01_fw_read(void *handle, uint64_t offset, void *to, size_t length);
void nt01_fw_close(void *handle);
}

namespace {

struct PartitionCtx {
    uint32_t lun;
    uint64_t first;
    uint64_t cached;
    uint8_t block[4096];
};

struct ModemImage {
    QcomMdtSplit split;
    FatFile piece[QCOM_MDT_MAX_SEGMENTS];
    uint64_t pieceBase[QCOM_MDT_MAX_SEGMENTS];
};

struct FwHandle {
    vnode_t vnode;
    ModemImage *modem;
};

struct MemCtx {
    const uint8_t *buf;
    uint64_t len;
};

int memRead(void *c, uint64_t off, void *dst, size_t len) {
    const MemCtx *mc = static_cast<const MemCtx *>(c);
    if (off > mc->len || len > mc->len - off) return -1;
    memcpy(dst, mc->buf + off, len);
    return 0;
}

FatVolume *gVolume;

int partitionRead(void *context, uint64_t offset, void *to, size_t length) {
    PartitionCtx *p = static_cast<PartitionCtx *>(context);
    uint8_t *out = static_cast<uint8_t *>(to);
    while (length) {
        const uint64_t lba = offset / 4096ull;
        const size_t within = static_cast<size_t>(offset % 4096ull);
        if (!within && length >= 4096u) {
            const uint32_t n = (length / 4096u > 256u) ? 256u : static_cast<uint32_t>(length / 4096u);
            if (!native_ufs_part_read(p->lun, p->first + lba, n, out)) return EIO;
            out += static_cast<size_t>(n) * 4096u;
            offset += static_cast<uint64_t>(n) * 4096ull;
            length -= static_cast<size_t>(n) * 4096u;
            continue;
        }
        if (p->cached != lba) {
            p->cached = UINT64_MAX;
            if (!native_ufs_part_read(p->lun, p->first + lba, 1u, p->block)) return EIO;
            p->cached = lba;
        }
        const size_t take = (4096u - within < length) ? (4096u - within) : length;
        memcpy(out, p->block + within, take);
        out += take;
        offset += take;
        length -= take;
    }
    return 0;
}

int mountPartition() {
    static const char *const kNames[2] = {"modem_a", "modem_b"};
    if (gVolume) return 0;
    PartitionCtx *p = static_cast<PartitionCtx *>(IOMallocData(sizeof(PartitionCtx)));
    FatVolume *v = static_cast<FatVolume *>(IOMallocData(sizeof(FatVolume)));
    if (!p || !v) {
        if (p) IOFreeData(p, sizeof(PartitionCtx));
        if (v) IOFreeData(v, sizeof(FatVolume));
        return ENOMEM;
    }
    memset(p, 0, sizeof(*p));
    memset(v, 0, sizeof(*v));
    int rc = ENOENT;
    for (unsigned i = 0u; i < 2u && rc != 0; ++i) {
        uint64_t blocks = 0ull;
        if (!native_ufs_part_find(kNames[i], &p->lun, &p->first, &blocks)) {
            rc = ENXIO;
            continue;
        }
        p->cached = UINT64_MAX;
        rc = fat_mount(v, blocks * 4096ull, partitionRead, p) ? EFTYPE : 0;
    }
    if (rc) {
        IOFreeData(p, sizeof(PartitionCtx));
        IOFreeData(v, sizeof(FatVolume));
        return rc;
    }
    gVolume = v;
    return 0;
}

int pieceRead(void *context, unsigned piece, uint64_t offset, void *to, size_t length) {
    ModemImage *m = static_cast<ModemImage *>(context);
    return fat_read(gVolume, &m->piece[piece], m->pieceBase[piece] + offset, to, length);
}

int openModem(const char *name, ModemImage **image, uint64_t *size) {
    char path[64];
    int rc = mountPartition();
    if (rc) return rc;
    ModemImage *m = static_cast<ModemImage *>(IOMallocData(sizeof(ModemImage)));
    if (!m) return ENOMEM;
    memset(m, 0, sizeof(*m));

    bool usedMdt = false;
    FatFile headers = {};
    snprintf(path, sizeof(path), "image/%s.b00", name);
    rc = fat_open(gVolume, path, &headers);
    if (rc == FatNotFound) {
        snprintf(path, sizeof(path), "image/%s.mdt", name);
        rc = fat_open(gVolume, path, &headers);
        usedMdt = (rc == FatOk);
    }
    if (rc == FatNotFound) rc = ENOENT;
    else if (rc) rc = EIO;
    else if (headers.size < 52u || headers.size > 64u * 1024u) rc = EFTYPE;

    uint8_t *bytes = rc ? nullptr : static_cast<uint8_t *>(IOMallocData(headers.size));
    if (!rc && !bytes) rc = ENOMEM;
    if (!rc && fat_read(gVolume, &headers, 0ull, bytes, headers.size)) rc = EIO;
    if (!rc && qcom_mdt_split(&m->split, bytes, headers.size)) rc = EFTYPE;

    QcomMdtImage parsed = {};
    bool haveParsed = false;
    if (!rc && usedMdt) {
        MemCtx ctx = {bytes, headers.size};
        if (qcom_mdt_parse(&parsed, headers.size, memRead, &ctx) == QcomMdtOk) {
            haveParsed = true;
        }
    }
    if (bytes) IOFreeData(bytes, headers.size);

    for (unsigned i = 0u; !rc && i < m->split.count; ++i) {
        if (!m->split.piece[i].size) continue;
        if (i == 0u && usedMdt) {
            m->piece[0] = headers;
            m->pieceBase[0] = 0ull;
            continue;
        }
        snprintf(path, sizeof(path), "image/%s.b%02u", name, i);
        const int frc = fat_open(gVolume, path, &m->piece[i]);
        if (frc == FatOk) {
            m->pieceBase[i] = 0ull;
            if (m->piece[i].size < m->split.piece[i].size) rc = EFTYPE;
        } else if (usedMdt && haveParsed && static_cast<int>(i) == parsed.hash &&
                   parsed.header_size + m->split.piece[i].size <= headers.size) {
            m->piece[i] = headers;
            m->pieceBase[i] = parsed.header_size;
        } else {
            rc = ENOENT;
        }
    }
    if (rc) {
        IOFreeData(m, sizeof(ModemImage));
        return rc;
    }
    *image = m;
    *size = m->split.size;
    return 0;
}

}  // namespace

extern "C" int nt01_fw_open(const char *path, void **handle, uint64_t *size) {
    if (!path || !handle || !size) return EINVAL;
    FwHandle *fw = static_cast<FwHandle *>(IOMallocData(sizeof(FwHandle)));
    if (!fw) return ENOMEM;
    memset(fw, 0, sizeof(*fw));
    int error = 0;
    if (strncmp(path, "modem:", 6u) == 0) {
        error = openModem(path + 6, &fw->modem, size);
    } else {
        vfs_context_t ctx = vfs_context_kernel();
        struct vnode_attr va;
        error = vnode_open(path, FREAD, 0, 0, &fw->vnode, ctx);
        if (!error) {
            VATTR_INIT(&va);
            VATTR_WANTED(&va, va_data_size);
            error = vnode_getattr(fw->vnode, &va, ctx);
            if (!error && (!VATTR_IS_SUPPORTED(&va, va_data_size) || !va.va_data_size)) {
                error = EFTYPE;
            }
            if (error) {
                vnode_close(fw->vnode, FREAD, ctx);
                fw->vnode = nullptr;
            } else {
                *size = va.va_data_size;
            }
        }
    }
    if (error) {
        IOFreeData(fw, sizeof(FwHandle));
        return error;
    }
    *handle = fw;
    return 0;
}

extern "C" int nt01_fw_read(void *handle, uint64_t offset, void *to, size_t length) {
    FwHandle *fw = static_cast<FwHandle *>(handle);
    if (!fw || !to) return EINVAL;
    if (fw->modem) {
        return qcom_mdt_split_read(&fw->modem->split, pieceRead, fw->modem, offset, to, length) ? EIO : 0;
    }
    vfs_context_t ctx = vfs_context_kernel();
    uint8_t *out = static_cast<uint8_t *>(to);
    while (length) {
        const int want = (length > (1u << 30)) ? (1 << 30) : static_cast<int>(length);
        int resid = want;
        const int error = vn_rdwr(UIO_READ, fw->vnode, reinterpret_cast<char *>(out), want,
                                  static_cast<off_t>(offset), UIO_SYSSPACE, IO_NOAUTH,
                                  vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
        if (error) return error;
        if (resid == want) return EIO;
        out += want - resid;
        offset += static_cast<uint64_t>(want - resid);
        length -= static_cast<size_t>(want - resid);
    }
    return 0;
}

extern "C" void nt01_fw_close(void *handle) {
    FwHandle *fw = static_cast<FwHandle *>(handle);
    if (!fw) return;
    if (fw->modem) IOFreeData(fw->modem, sizeof(ModemImage));
    if (fw->vnode) vnode_close(fw->vnode, FREAD, vfs_context_kernel());
    IOFreeData(fw, sizeof(FwHandle));
}
