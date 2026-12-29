// SPDX-License-Identifier: Apache-2.0
#include "LinuxSandbox.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QLibraryInfo>
#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#if __has_include(<linux/landlock.h>)
# include <linux/landlock.h>
#endif

// Older distribution headers name fewer rights than kernels have. The numbers
// are the ABI's own, and each is only asked of a kernel that says it has it.
#ifndef LANDLOCK_ACCESS_FS_REFER
# define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
# define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif

namespace {
enum class Isolation { Enforced, Unavailable, Error };

Isolation restrictPaths(const QString &package, const QString &data, quint16 port)
{
#if defined(SYS_landlock_create_ruleset) && defined(LANDLOCK_ACCESS_FS_READ_FILE)
    const auto abi = syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 1)
        return errno == ENOSYS || errno == EOPNOTSUPP ? Isolation::Unavailable : Isolation::Error;

    // The Landlock ABI evolves separately from distribution build headers. Pass only
    // the fields supported by the running kernel. FS bits 0..12 were defined by ABI 1,
    // REFER by ABI 2, TRUNCATE by ABI 3 and IOCTL_DEV by ABI 5.
    struct { quint64 fs; quint64 net; } rules{};
    const int bits = abi >= 5 ? 16 : abi >= 3 ? 15 : abi == 2 ? 14 : 13;
    rules.fs = (quint64(1) << bits) - 1;
    if (abi >= 4)
        rules.net = 3; // LANDLOCK_ACCESS_NET_{BIND,CONNECT}_TCP
    const int fd = int(syscall(SYS_landlock_create_ruleset, &rules,
                               abi >= 4 ? sizeof(rules) : sizeof(rules.fs), 0));
    if (fd < 0)
        return Isolation::Error;
    auto allowRead = [fd](const QString &path, bool required = false) {
        if (path.isEmpty() || path == "/") return !required;
        const auto bytes = QFile::encodeName(path);
        const int handle = open(bytes.constData(), O_PATH | O_CLOEXEC);
        if (handle < 0) return !required && (errno == ENOENT || errno == ENOTDIR);
        landlock_path_beneath_attr allowed{};
        allowed.parent_fd = handle;
        allowed.allowed_access = LANDLOCK_ACCESS_FS_READ_FILE;
        if (QFileInfo(path).isDir()) allowed.allowed_access |= LANDLOCK_ACCESS_FS_READ_DIR;
        const bool ok = syscall(SYS_landlock_add_rule, fd, LANDLOCK_RULE_PATH_BENEATH, &allowed, 0) == 0;
        close(handle);
        return ok;
    };
    // No user profile, temporary data directory or general /etc or /proc access.
    bool valid = allowRead(package, true);
    const QStringList runtimePaths{
        "/usr/lib", "/usr/lib64", "/lib", "/lib64", "/etc/ld.so.cache",
        "/dev/urandom", "/etc/localtime", "/usr/share/zoneinfo",
        QDir(QLibraryInfo::path(QLibraryInfo::LibrariesPath)).canonicalPath(),
        QLibraryInfo::path(QLibraryInfo::PluginsPath) + "/tls"
    };
    for (const auto &path : runtimePaths)
        valid = valid && allowRead(path);
    if (!data.isEmpty()) {
        // The plugin's data is where the host writes its storage: a file made
        // whole under a temporary name and renamed over the last one, and a
        // folder the plugin asks to have removed. Nothing else is writable, so
        // no file of any other folder can be made, removed or truncated, and a
        // rename can't take a file out of this one for want of rights there.
        // REFER (ABI 2) and TRUNCATE (ABI 3) cover the rename and the O_TRUNC
        // of the write; kernels without them go without.
        const int handle = open(QFile::encodeName(data).constData(), O_PATH | O_CLOEXEC);
        if (handle >= 0) {
            landlock_path_beneath_attr allowed{};
            allowed.parent_fd = handle;
            allowed.allowed_access = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR
                | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR
                | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_DIR
                | (abi >= 2 ? LANDLOCK_ACCESS_FS_REFER : 0) | (abi >= 3 ? LANDLOCK_ACCESS_FS_TRUNCATE : 0);
            valid = syscall(SYS_landlock_add_rule, fd, LANDLOCK_RULE_PATH_BENEATH, &allowed, 0) == 0 && valid;
            close(handle);
        } else {
            valid = false;
        }
    }
    if (port) {
        for (const auto *path : {"/etc/ssl/certs", "/etc/ssl/cert.pem", "/etc/pki/tls/certs",
                                 "/usr/share/ca-certificates", "/etc/ssl/openssl.cnf"})
            valid = valid && allowRead(QString::fromLatin1(path));
        if (abi >= 4) {
            // LANDLOCK_RULE_NET_PORT accepts a TCP port, not a hostname or peer address.
            const struct { quint64 access; quint64 port; } rule{2, port};
            valid = valid && syscall(SYS_landlock_add_rule, fd, 2, &rule, 0) == 0;
        }
    }
    valid = valid && syscall(SYS_landlock_restrict_self, fd, 0) == 0;
    close(fd);
    if (!valid) return Isolation::Error;
    return abi >= 4 ? Isolation::Enforced : Isolation::Unavailable;
#else
    Q_UNUSED(package)
    Q_UNUSED(data)
    Q_UNUSED(port)
    return Isolation::Unavailable;
#endif
}

// The filter has no notion of a path, so it keeps out what nothing under the
// data directory needs. The storage's write-then-rename is open(O_CREAT|
// O_TRUNC), write, close and rename(2), and removeDataDir is what listing and
// deleting are, open, getdents, unlink and rmdir: none of those is denied.
// What is, and stays, are the other ways to the same ends: ftruncate and
// truncate (the host truncates through O_TRUNC at open, which Landlock
// confines to the data directory), utimensat and the utime family (a write
// sets the times), and fchmod, fchmodat and the chown family (a file is made
// with its mode in the open that makes it). Relieving them here would relieve
// them everywhere.

Isolation restrictCalls(bool network)
{
#if defined(SYS_seccomp) && (defined(__x86_64__) || defined(__aarch64__)) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    constexpr quint32 denied = SECCOMP_RET_ERRNO | EPERM;
    constexpr quint32 accepted = SECCOMP_RET_ALLOW;
    std::vector<sock_filter> code;
    const auto load = [&](quint32 offset) { code.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offset)); };
    const auto ret = [&](quint32 result) { code.push_back(BPF_STMT(BPF_RET | BPF_K, result)); };
    const auto match = [&](quint32 call, quint8 skip = 1) {
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, skip));
    };
    load(offsetof(seccomp_data, arch));
# if defined(__aarch64__)
    match(AUDIT_ARCH_AARCH64);
# else
    match(AUDIT_ARCH_X86_64);
# endif
    code.push_back(BPF_STMT(BPF_JMP | BPF_JA, 1));
    ret(denied);
    load(offsetof(seccomp_data, nr));
# if defined(__x86_64__)
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x40000000u, 0, 1));
    ret(denied); // x32 uses a different syscall numbering scheme.
# endif
    // Qt thread pools need pthread_create, but process creation and exec are forbidden.
# ifdef SYS_clone3
    match(SYS_clone3);
    ret(SECCOMP_RET_ERRNO | ENOSYS); // libc falls back to clone with inspectable flags.
# endif
    match(SYS_clone, 4);
    load(offsetof(seccomp_data, args[0]));
    code.push_back(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 0, 1));
    ret(accepted);
    ret(denied);

    if (network) {
        // The authenticated broker uses IPv4 TCP only. DNS is resolved by Core.
        match(SYS_socket, 6);
        load(offsetof(seccomp_data, args[0]));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_INET, 0, 3));
        load(offsetof(seccomp_data, args[1]));
        code.push_back(BPF_STMT(BPF_ALU | BPF_AND | BPF_K, 0xf));
        code.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SOCK_STREAM, 1, 0));
        ret(denied);
        load(offsetof(seccomp_data, nr));
    } else {
        match(SYS_socket);
        ret(denied);
        match(SYS_connect);
        ret(denied);
    }
    for (const auto call : {
        SYS_execve, SYS_execveat, SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev,
        SYS_kill, SYS_bind, SYS_listen, SYS_accept, SYS_accept4, SYS_mount, SYS_umount2,
        SYS_pivot_root, SYS_setns, SYS_unshare, SYS_open_by_handle_at, SYS_bpf,
        SYS_keyctl, SYS_request_key, SYS_add_key, SYS_perf_event_open,
        SYS_truncate, SYS_ftruncate, SYS_fchmod, SYS_fchmodat, SYS_fchown, SYS_fchownat,
        SYS_setxattr, SYS_lsetxattr, SYS_fsetxattr, SYS_removexattr, SYS_fremovexattr,
        SYS_lremovexattr, SYS_utimensat,
# ifdef SYS_chmod
        SYS_chmod, SYS_chown, SYS_lchown, SYS_utime, SYS_utimes,
# endif
# ifdef SYS_fork
        SYS_fork, SYS_vfork,
# endif
# ifdef SYS_fchmodat2
        SYS_fchmodat2,
# endif
# ifdef SYS_pidfd_getfd
        SYS_pidfd_getfd,
# endif
# ifdef SYS_pidfd_send_signal
        SYS_pidfd_send_signal,
# endif
# ifdef SYS_io_uring_setup
        SYS_io_uring_setup, SYS_io_uring_register, SYS_io_uring_enter,
# endif
    }) {
        match(call);
        ret(denied);
    }
    ret(accepted);
    sock_fprog program{static_cast<unsigned short>(code.size()), code.data()};
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) == 0)
        return Isolation::Enforced;
    return errno == ENOSYS ? Isolation::Unavailable : Isolation::Error;
#else
    Q_UNUSED(network)
    return Isolation::Unavailable;
#endif
}
} // namespace

LinuxSandbox::Result LinuxSandbox::enter(const QString &package, const QString &data, quint16 brokerPort)
{
    if (prctl(PR_SET_DUMPABLE, 0) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
        return Result::Failed;
    const auto fs = restrictPaths(package, data, brokerPort);
    const auto calls = restrictCalls(brokerPort != 0);
    if (fs == Isolation::Error || calls == Isolation::Error) return Result::Failed;
    if (fs != Isolation::Enforced || calls != Isolation::Enforced)
        return Result::Partial;
    return Result::Applied;
}
