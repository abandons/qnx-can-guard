#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>

#include "../common/can_ipc.h"
#include "../common/guard_policy.h"

#define SNAPSHOT_BUF_SIZE 4096

static guard_state_t g_state;
static volatile sig_atomic_t g_running = 1;

static uint64_t now_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb_ptr) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)ocb_ptr;
    int nonblock = 0;
    int status = iofunc_read_verify(ctp, msg, ocb, &nonblock);
    if (status != EOK) {
        return status;
    }

    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    static char snap[SNAPSHOT_BUF_SIZE];
    size_t total_len = guard_policy_format_snapshot(&g_state, now_monotonic_ns(),
                                                    snap, sizeof(snap));

    if ((size_t)ocb->offset >= total_len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }

    size_t avail  = total_len - (size_t)ocb->offset;
    size_t nbytes = msg->i.nbytes < avail ? msg->i.nbytes : avail;

    ocb->offset += (off_t)nbytes;
    MsgReply(ctp->rcvid, (int64_t)nbytes, snap + (ocb->offset - (off_t)nbytes), nbytes);
    return _RESMGR_NOREPLY;
}

static int handle_ipc_msg(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)code;
    (void)flags;
    (void)handle;

    if (ctp->size < (int)sizeof(uint16_t)) {
        MsgError(ctp->rcvid, EINVAL);
        return 0;
    }

    struct _client_info cinfo;
    if (ConnectClientInfo(ctp->info.scoid, &cinfo, 0) != 0) {
        MsgError(ctp->rcvid, EACCES);
        return 0;
    }
    if (cinfo.cred.euid != 0) {
        MsgError(ctp->rcvid, EPERM);
        return 0;
    }

    uint16_t msg_type = *(const uint16_t *)ctp->msg;
    guard_reply_t reply;
    memset(&reply, 0, sizeof(reply));
    uint64_t now_ns = now_monotonic_ns();

    if (msg_type == MSG_CAN_FRAME) {
        if (ctp->size < (int)sizeof(can_frame_msg_t)) {
            MsgError(ctp->rcvid, EINVAL);
            return 0;
        }
        const can_frame_msg_t *f = (const can_frame_msg_t *)ctp->msg;
        uint64_t ts = (f->rx_ns != 0) ? f->rx_ns : now_ns;
        guard_policy_process_frame(&g_state, f, ts, &reply);
    } else if (msg_type == MSG_RECOVERY_REPORT) {
        if (ctp->size < (int)sizeof(recovery_report_msg_t)) {
            MsgError(ctp->rcvid, EINVAL);
            return 0;
        }
        const recovery_report_msg_t *r = (const recovery_report_msg_t *)ctp->msg;
        guard_policy_on_recovery_report(&g_state, r, now_ns);
        reply.status       = 0;
        reply.total_frames = g_state.total_frames;
        reply.alert_count  = guard_total_alerts(&g_state);
    } else if (msg_type == MSG_DRV_READY) {
        if (ctp->size < (int)sizeof(drv_ready_msg_t)) {
            MsgError(ctp->rcvid, EINVAL);
            return 0;
        }
        const drv_ready_msg_t *m = (const drv_ready_msg_t *)ctp->msg;
        guard_policy_on_drv_ready(&g_state, m, now_ns);
        reply.status       = 0;
        reply.total_frames = g_state.total_frames;
        reply.alert_count  = guard_total_alerts(&g_state);
    } else {
        MsgError(ctp->rcvid, ENOSYS);
        return 0;
    }

    MsgReply(ctp->rcvid, EOK, &reply, sizeof(reply));
    return 0;
}

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

int main(void) {
    guard_policy_init(&g_state, now_monotonic_ns());

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return EXIT_FAILURE;
    }

    resmgr_attr_t resmgr_attr;
    memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max   = 1;
    resmgr_attr.msg_max_size = 2048;

    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t      io_funcs;
    static iofunc_attr_t          attr;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;

    iofunc_attr_init(&attr, S_IFCHR | 0644, NULL, NULL);

    int id = resmgr_attach(dpp, &resmgr_attr, GUARD_DEV_PATH,
                           _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
    if (id == -1) {
        perror("resmgr_attach");
        return EXIT_FAILURE;
    }

    if (message_attach(dpp, NULL, MSG_CAN_FRAME, MSG_DRV_READY,
                       handle_ipc_msg, NULL) == -1) {
        perror("message_attach");
        return EXIT_FAILURE;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return EXIT_FAILURE;
    }

    printf("[can_guard_resmgr] v2.0 mounted %s (pid=%d)\n", GUARD_DEV_PATH, (int)getpid());
    fflush(stdout);

    while (g_running) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            if (errno == EINTR) {
                continue;
            }
            perror("dispatch_block");
            break;
        }
        dispatch_handler(ctp);
    }

    resmgr_detach(dpp, id, _RESMGR_DETACH_ALL);
    return EXIT_SUCCESS;
}
