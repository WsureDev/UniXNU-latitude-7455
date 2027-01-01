#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the boot patch against an in-memory VFS. No owner volume is opened."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


PATCHES = Path(__file__).resolve().parents[1] / "patches" / "xnu"
PATCH = PATCHES / "thena-probe.patch"


def installer_source():
    """Use the actual new functions, omitting only XNU's private header."""
    additions = [line[1:] for line in PATCH.read_text().split("\n@@ ")[1].splitlines()
                 if line.startswith("+") and not line.startswith("+#include")]
    return "\n".join(additions)


MOCK = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define user_addr_t uintptr_t
typedef int proc_t, vfs_context_t;
struct mkdir_args { user_addr_t path; int mode; };
struct renameatx_np_args { int fromfd, tofd; user_addr_t from, to; int flags; };
struct vnode_attr { int va_uid, va_mode, va_nlink; };
struct node { const char *path; int type; struct vnode_attr attr; const char *data; };
typedef struct node *vnode_t;
enum { ABSENT, VDIR, VREG, VLNK, DEVICE };
enum { VNODE_LOOKUP_NOFOLLOW_ANY = 1, VNODE_LOOKUP_NOFOLLOW = 2 };
enum { AT_FDCWD = -2, RENAME_NOFOLLOW_ANY = 1, RENAME_EXCL = 2 };
enum { S_IWOTH = 0002, S_IWGRP = 0020 };
enum { CTLTYPE_STRING = 1, CTLFLAG_RD = 2, CTLFLAG_LOCKED = 4 };
#define NULLVP NULL
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define VATTR_INIT(va) ((void)0)
#define VATTR_WANTED(va, field) ((void)0)
#define VATTR_IS_SUPPORTED(va, field) true
#define VATTR_IS(va, field, expected) ((va)->field == (expected))
#define vnode_getattr(vp, va, ctx) (*(va) = (vp)->attr, 0)
#define vnode_vtype(vp) ((vp)->type)
#define vfs_context_current() 1
#define vfs_context_kernel() 2
#define copyout(src, dst, length) (memcpy((void *)(dst), (src), (length)), 0)
#define vn_rdwr(op, vp, buf, len, off, seg, flags, cred, resid, proc) read_header(vp, buf, len, resid)
#define SYSCTL_HANDLER_ARGS (void *oidp, void *arg1 __attribute__((unused)), \
    int arg2 __attribute__((unused)), const char **req)
#define SYSCTL_PROC(parent, id, name, flags, ptr, arg, handler, fmt, descr) \
    _Static_assert((flags) == (CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED), "read-only OID"); \
    static int (*name) SYSCTL_HANDLER_ARGS = handler
static int sysctl_handle_string(void *oid, void *ptr, int size, const char **out) {
    assert(!oid && size == 0);
    *out = ptr;
    return 0;
}
#undef strlcpy
#define strlcpy mock_strlcpy
static size_t mock_strlcpy(char *out, const char *in, size_t size) {
    assert(strlen(in) < size);
    strcpy(out, in);
    return strlen(in);
}

#define DIRECTORY(path, mode) {path, VDIR, {0, mode, 1}, NULL}
#define MISSING(path) {path, ABSENT, {0, 0, 1}, NULL}
#define SCRIPT "/private/var/ngpu/bin/thena-wifi-probe.sh"
#define AGENT "/Library/LaunchAgents/org.unixnu.thena.wifi-probe.plist"
static struct node nodes[] = {
    DIRECTORY("/private", 0755), DIRECTORY("/private/var", 0755),
    DIRECTORY("/private/var/ngpu", 0755), MISSING("/private/var/ngpu/bin"),
    DIRECTORY("/Library", 0755), DIRECTORY("/Library/LaunchAgents", 0755),
    MISSING(SCRIPT), MISSING(SCRIPT ".new"), MISSING(AGENT), MISSING(AGENT ".new")
};
static int refs, writes, publishes, events, script_status, agent_status;
static int write_error, rename_error;
static vnode_t node(const char *path) {
    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
        if (!strcmp(path, nodes[i].path)) return &nodes[i];
    }
    assert(false && "unexpected path");
    return NULL;
}
static int vnode_lookup(const char *path, int flags, vnode_t *out, int ctx) {
    assert(flags == (VNODE_LOOKUP_NOFOLLOW_ANY | VNODE_LOOKUP_NOFOLLOW));
    assert(ctx == (strncmp(path, "/Library", strlen("/Library")) ? vfs_context_current() : vfs_context_kernel()));
    if (node(path)->type == ABSENT) return ENOENT;
    ++refs;
    *out = node(path);
    return 0;
}
static void vnode_put(vnode_t vp) { assert(vp && refs > 0); --refs; }
static int mkdir(proc_t p, struct mkdir_args *req, int *result) {
    vnode_t dir = node((const char *)req->path);
    assert(!p && result && dir->type == ABSENT && req->mode == 0755);
    dir->type = VDIR;
    dir->attr.va_mode = req->mode;
    return 0;
}
static int read_header(vnode_t vp, char *buf, int len, int *resid) {
    assert(vp->type == VREG);
    size_t size = strlen(vp->data);
    if (size > (size_t)len) size = (size_t)len;
    memcpy(buf, vp->data, size);
    *resid = len - (int)size;
    return 0;
}
static bool native_gpu_addon_equal(vnode_t vp, const uint8_t *data, size_t len, uint32_t mode, int ctx) {
    assert(ctx && vp->type == VREG);
    return mode == (uint32_t)vp->attr.va_mode && len == strlen(vp->data) && !memcmp(vp->data, data, len);
}
static int native_gpu_addon_write(const char *path, const uint8_t *data, size_t len, uint32_t mode, int ctx) {
    assert(ctx && len == strlen((const char *)data));
    assert(!strcmp(path, SCRIPT ".new") || !strcmp(path, AGENT ".new"));
    if (!strcmp(path, AGENT ".new")) assert(node(SCRIPT)->type == VREG);
    if (write_error) return write_error;
    ++writes;
    node(path)->type = VREG;
    node(path)->data = (const char *)data;
    node(path)->attr.va_mode = (int)mode;
    return 0;
}
static int renameatx_np(proc_t p, struct renameatx_np_args *req, int *result) {
    vnode_t src = node((const char *)req->from), dst = node((const char *)req->to);
    assert(!p && result && src->type == VREG && req->fromfd == AT_FDCWD && req->tofd == AT_FDCWD);
    assert(req->flags == (RENAME_NOFOLLOW_ANY | (dst->type == ABSENT ? RENAME_EXCL : 0)));
    if (rename_error) return rename_error;
    ++publishes;
    dst->data = src->data;
    dst->type = VREG;
    dst->attr = src->attr;
    src->type = ABSENT;
    return 0;
}
#define printf probe_event
static void probe_event(const char *fmt, int script, int agent) {
    assert(!strcmp(fmt, "Thena Probe install script=%d agent=%d\n"));
    ++events;
    script_status = script;
    agent_status = agent;
}
"""


CASES = r"""
static const char *script_data = "#!/bin/sh\n# org.unixnu.thena.wifi-probe\necho testing\n";
static const char *agent_data = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!-- org.unixnu.thena.wifi-probe -->\n<plist/>\n";
const char *thena_probe_revision(void) { return "0123456789abcdef0123456789abcdef01234567"; }
const char *thena_probe_wlan(void) { return "Thena WLAN observation\n"; }
const char *thena_probe_script(void) { return script_data; }
const char *thena_probe_agent(void) { return agent_data; }

static void boot(int script, int agent) {
    char scratch[sizeof(AGENT ".new") + sizeof(AGENT)];
    events = 0;
    thena_probe_install(0, (user_addr_t)scratch);
    assert(!refs && events == 1 && script_status == script && agent_status == agent);
}

int main(void) {
    const char *value;
    assert(!thena_revision(NULL, NULL, 0, &value) && !strcmp(value, thena_probe_revision()));
    assert(!thena_wlan(NULL, NULL, 0, &value) && !strcmp(value, thena_probe_wlan()));

    vnode_t dir = node("/private/var/ngpu"), script = node(SCRIPT), agent = node(AGENT);
    dir->type = VLNK;
    boot(ENOTDIR, ECANCELED);
    dir->type = VDIR;
    dir->attr.va_mode = 0775;
    boot(EPERM, ECANCELED);
    dir->attr.va_mode = 0755;
    assert(node("/private/var/ngpu/bin")->type == ABSENT);
    script->type = DEVICE;
    boot(EEXIST, ECANCELED);
    script->type = VLNK;
    boot(EEXIST, ECANCELED);
    script->type = VREG;
    script->data = "foreign";
    boot(EEXIST, ECANCELED);
    script->data = script_data;
    script->attr.va_nlink = 2;
    boot(EPERM, ECANCELED);
    script->attr.va_nlink = 1;
    script->attr.va_uid = 1;
    boot(EPERM, ECANCELED);
    script->attr.va_uid = 0;
    script->type = ABSENT;
    assert(!writes && !publishes);

    boot(0, 0);
    assert(script->attr.va_mode == 0755 && agent->attr.va_mode == 0644);
    boot(-1, -1);
    assert(writes == 2 && publishes == 2);
    const char *old = script->data;
    script_data = THENA_SCRIPT_HEADER "new script\n";
    node(SCRIPT ".new")->type = VLNK;
    boot(EEXIST, ECANCELED);
    node(SCRIPT ".new")->type = ABSENT;
    write_error = EIO;
    boot(EIO, ECANCELED);
    write_error = 0;
    rename_error = EACCES;
    boot(EACCES, ECANCELED);
    assert(script->data == old && publishes == 2);
    rename_error = 0;
    boot(0, -1);
    assert(script->data == script_data && writes == 3 && publishes == 3);
    agent->data = "foreign agent";
    boot(-1, EEXIST);
    assert(!strcmp(agent->data, "foreign agent") && writes == 3);
    agent->data = agent_data;
    agent->attr.va_mode = 0600;
    boot(-1, 0);
    assert(agent->attr.va_mode == 0644);
    script_data = "unmarked";
    boot(EINVAL, ECANCELED);
    return 0;
}
"""


class ProbeInstallTest(unittest.TestCase):
    def test_registration_and_owner_data_hook(self):
        series = (PATCHES / "series").read_text().splitlines()
        self.assertEqual(series.count(PATCH.name), 1)
        self.assertLess(series.index("yoga-macos-startup.patch"), series.index(PATCH.name))
        patch = PATCH.read_text()
        self.assertIn("yoga_macos_runtime_standins(p, scratch);\n+\tthena_probe_install(p, scratch);", patch)
        for name in ("thena_revision", "thena_wlan"):
            self.assertIn(f"SYSCTL_PROC(_kern, OID_AUTO, {name},", patch)

    @unittest.skipUnless(shutil.which("cc"), "host C compiler required")
    def test_boot_and_refresh(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "probe-install"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-x", "c", "-", "-o", str(exe)], text=True, check=True,
                           input=MOCK + installer_source() + CASES)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
