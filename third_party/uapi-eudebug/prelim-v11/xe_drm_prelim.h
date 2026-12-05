/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2023 Intel Corporation
 */

#ifndef _XE_DRM_PRELIM_H_
#define _XE_DRM_PRELIM_H_

#include <linux/limits.h>

#include "xe_drm.h"

/**
 * DOC: Xe PRELIM uAPI
 *
 * Reasoning:
 *
 * The DRM community imposes some strict requirements on the uAPI:
 *
 * - https://www.kernel.org/doc/html/latest/gpu/drm-uapi.html#open-source-userspace-requirements
 * - "The open-source userspace must not be a toy/test application, but the real thing."
 * - "The userspace patches must be against the canonical upstream, not some vendor fork."
 *
 * In some very specific cases, there will be a particular need to get a preliminary and
 * non-upstream uAPI merged in some of our branches. When this happens, the uAPI cannot
 * take a risk of conflicting IOCTL ranges with other preliminary uAPI or with a possible
 * real user space uAPI that could win the race towards upstream.
 *
 * 'PRELIM' uAPIs are APIs that are not yet merged on upstream. They were designed to be
 * in a different range in a way that the divergence with the upstream and other development
 * branches can be controlled and the conflicts minimized.
 *
 * It is also a mechanism that prevents user space regressions since the prelim modification
 * is always in a two-phase approach, where upstream and prelim can coexist for a period of
 * time while the UMDs adjust to the changes.
 *
 * Rules:
 *
 * - Communication will happen on a specific Teams channel: KMD uAPI Changes
 * - APIs to be considered Preliminary / WIP / Temporary to what will eventually be in upstream.
 *   It's designed to allow kernel and userspace to work together and make sure it works with all
 *   components before committing to support it forever in upstream (we don't want to break Linux's
 *   rule about not breaking userspace).
 * - IOCTL in separate file (this one).
 * - IOCTL, flags, enums, or any number that might conflict should be in separated range
 *   (i.e end of range like IOCTL numbers).
 * - PRELIM prefix mandatory in any define, struct, or non-static functions in PRELIM source files
 *   called by other source files (i.e xe_perf_ioctl -> prelim_xe_perf_ioctl)
 * - Code .c/.h using PRELIM should also be placed in prelim/ sub-directory for easier rebase.
 * - Two-Phase removal:
 *
 *   + When API needs to be modified in non-backwards compatible ways, the current PRELIM API
 *     cannot be removed (yet).
 *   + Either because it must change the behavior or because the final upstream one has landed.
 *   + If a new PRELIM is needed, it needs to be added as a new PRELIM_V<n+1> without removing the
 *     PRELIM_V<n>.
 *   + The previous one can only be removed after all user space components confirmed they are not
 *     using.
 *
 * Other prelim considerations:
 *
 * - Out of tree Sysfs and debugfs need to stay behind a 'prelim' directory.
 * - Out of tree module-parameters need to be identified by a PRELIM prefix.
 *   (xe.prelim_my_awesome_param=not_default)
 * - Internal/downstream declarations must be added here, not to xe_drm.h.
 * - The values in xe_drm_prelim.h must also be kept synchronized with values in xe_drm.h.
 * - PRELIM ioctl's: IOCTL numbers go down from 0x5f
 */

/*
 * Default marker for PRELIM values in shared flags/extensions
 */
#define PRELIM_DRM_XE_VALUE_INDICATOR		(1 << 16)

/*
 * Default mask for PRELIM values created by PRELIM_DRM_XE_VALUE_INDICATOR.
 * The PRELIM value shall be created by:
 * PRELIM_DRM_XE_VALUE_INDICATOR | value
 * and 'value' shall be smaller than MASK value.
 */
#define PRELIM_DRM_XE_VALUE_MASK		0xffff

/*
 * Value of the PRELIM flag/extension without PRELIM INDICATOR
 */
#define PRELIM_DRM_XE_VALUE(val)		((val) & PRELIM_DRM_XE_VALUE_MASK)

/*
 * IOCTL numbers listed below are reserved, they are taken up by other
 * components. Please add an unreserved ioctl number here to reserve that
 * number.
 */

/*
 * Reserved IOCTL numbers for older eudebug uAPI:
 *  PRELIM_DRM_XE_DEBUG_METADATA_DESTROY    0x5c
 *  PRELIM_DRM_XE_DEBUG_METADATA_CREATE     0x5b
 *  PRELIM_DRM_XE_EUDEBUG_CONNECT           0x59
 * Not used anymore. Do not use them.
 */
#define PRELIM_V2_DRM_XE_EUDEBUG_CONNECT		0x58

#define PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT \
	DRM_IOW(DRM_COMMAND_BASE + PRELIM_V2_DRM_XE_EUDEBUG_CONNECT, struct prelim_v2_drm_xe_eudebug_connect)

/**
 * struct prelim_drm_xe_vm_bind_op_ext_debug_data - debug data extension struct for
 * :c:type:`drm_xe_vm_bind_op`
 *
 * The GPU VM can be annotated by issuing a bind operation with the
 * :c:member:`drm_xe_vm_bind_op.op` set to %PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA or
 * %PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA. Each such operation has to provide a
 * :c:type:`prelim_drm_xe_vm_bind_op_ext_debug_data` extension, which describes the
 * debug data to add or remove.
 *
 * This extension can either point to a file that contains relevant debug data
 * or annotate the VM range with a pseudopath by setting the
 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO flag and providing one of the supported
 * pseudopath values:
 *
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA
 *  - %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA
 *
 * The extension is chained through :c:member:`drm_xe_vm_bind_op.extensions`
 * with the name %PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA. It is required by,
 * and only valid for, the two debug data operations; any other extension, or
 * the extension on another operation, is rejected. The
 * :c:member:`drm_xe_vm_bind_op.pat_index` is ignored for these operations as
 * they annotate a range rather than map anything, so zero is fine.
 *
 * Debug data operations take effect as the ioctl processes them, they are not
 * ordered against earlier work on the bind exec queue. A
 * &DRM_IOCTL_XE_VM_BIND carrying a debug data operation therefore does not
 * support in-fences: any &struct drm_xe_sync without %DRM_XE_SYNC_FLAG_SIGNAL
 * fails the ioctl with -EOPNOTSUPP.
 */
struct prelim_drm_xe_vm_bind_op_ext_debug_data {
	/** @base: Base user extension */
	struct drm_xe_user_extension base;

	/** @addr: Address of the debug data mapping */
	__u64 addr;

	/** @range: Range of the debug data mapping */
	__u64 range;

#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO (1 << 0)
	/** @flags: Debug data flags */
	__u64 flags;

	/**
	 * @offset: Offset into the debug data file, MBZ when
	 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set
	 */
	__u64 offset;

	/** @reserved: Reserved */
	__u64 reserved;

	union {
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_MODULE_AREA	0x1
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SBA_AREA	0x2
#define PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_PSEUDO_SIP_AREA	0x3
		/**
		 * @pseudopath: Pseudopath used when
		 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set, the rest
		 * of the union MBZ then
		 */
		__u64 pseudopath;

		/**
		 * @pathname: Path to the debug data file, NUL terminated and
		 * not empty
		 */
		char pathname[PATH_MAX];
	};
};

#define PRELIM_DRM_XE_VM_BIND_OP_EXTENSION_DEBUG_DATA	(PRELIM_DRM_XE_VALUE_INDICATOR | 0x1)

/* Values of drm_xe_vm_bind_op.op */
#define PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA		(PRELIM_DRM_XE_VALUE_INDICATOR | 0x0)
#define PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA	(PRELIM_DRM_XE_VALUE_INDICATOR | 0x1)

/*
 * PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG - Make the queue debuggable
 * by an EU debugger. The queue runs in runalone mode (up to Xe3), one engine
 * at a time, with a preemption timeout of 0. Fails with -EINVAL unless the
 * value has PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE set, optionally
 * together with PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE, and
 * the queue is a width 1 render or compute queue on a VM created with
 * DRM_XE_VM_CREATE_FLAG_FAULT_MODE, not combined with
 * DRM_XE_EXEC_QUEUE_SET_PROPERTY_PXP_TYPE or
 * DRM_XE_EXEC_QUEUE_SET_PROPERTY_MULTI_GROUP. Fails with -EOPNOTSUPP if the
 * kernel is built without CONFIG_PRELIM_DRM_XE_EUDEBUG or the GuC does not
 * support debug contexts, and with -EPERM if eudebug is not enabled through
 * sysfs.
 * PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE makes an unhandled
 * pagefault raise an EU exception reported to the debugger, instead of a
 * catastrophic error and engine reset. Fails with -EOPNOTSUPP before Xe3p.
 */
#define   PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG		(PRELIM_DRM_XE_VALUE_INDICATOR | 0x0)
#define     PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_ENABLE		(1 << 0)
#define     PRELIM_DRM_XE_EXEC_QUEUE_EUDEBUG_FLAG_PAGEFAULT_ENABLE	(1 << 1)

/**
 * struct prelim_v2_drm_xe_eudebug_connect - Input of &PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT
 *
 * This structure is used to connect to an eudebug interface of target drm file.
 *
 * On connect, the resources the target already has are first relayed to
 * the debugger as events. This is called discovery. The events are
 * queued before the ioctl returns. If they do not fit the event queue,
 * the ioctl fails with -ENOSPC.
 *
 * The ioctl waits for the target's resource ioctls in flight to finish,
 * and fails with -EINTR if a fatal signal arrives meanwhile.
 */
struct prelim_v2_drm_xe_eudebug_connect {
	/** @extensions: Pointer to the first extension struct, if any */
	__u64 extensions;

	/** @fd: Debug target DRM client fd */
	__u64 fd;

	/** @flags: Flags, MBZ */
	__u64 flags;

	/** @reserved: MBZ */
	__u64 reserved;
};

/**
 * DOC: PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT
 *
 * Receive one event from the connection returned by
 * &PRELIM_DRM_IOCTL_V2_XE_EUDEBUG_CONNECT. The argument is a pointer to a
 * &struct prelim_drm_xe_eudebug_event filled in as described there.
 *
 * A connection starts out blocking, and then waits up to five seconds for
 * an event to arrive; O_NONBLOCK can be set on it with fcntl(). Only one
 * reader at a time is allowed on a connection.
 *
 * Return: 0 on success. Negative error code on failure:
 *
 * - -EMSGSIZE if the pending event is larger than the supplied len. len is
 *   updated with the size needed and the event stays queued.
 * - -ETIMEDOUT if the blocking wait expired with no event.
 * - -EAGAIN if O_NONBLOCK was set and no event was queued.
 * - -EBUSY if another thread is already reading on this connection.
 * - -ENOTCONN if the debug target is gone.
 *
 * Detaching discards whatever is still queued: the events describe resources
 * of a client that no longer exists, and the handles in them can no longer be
 * resolved. A debugger that gets -ENOTCONN, or EPOLLHUP from poll(), should
 * treat the event stream as having ended at an unspecified point rather than
 * assume it saw everything the target did.
 */
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_READ_EVENT		_IOWR('j', 0x0, struct prelim_drm_xe_eudebug_event)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT		_IOW('j', 0x4, struct prelim_drm_xe_eudebug_ack)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN		_IOW('j', 0x1, struct prelim_drm_xe_eudebug_vm_open)
#define PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL		_IOWR('j', 0x2, struct prelim_drm_xe_eudebug_eu_control)

/**
 * struct prelim_drm_xe_eudebug_event - Base type of event delivered by xe_eudebug.
 *
 * Base event for xe_eudebug interface.
 *
 * For receiving events :c:member:`prelim_drm_xe_eudebug_event.type` has to
 * be PRELIM_DRM_XE_EUDEBUG_EVENT_READ. On return, this is set to the type
 * of event received. :c:member:`prelim_drm_xe_eudebug_event.len` has to be
 * set to maximum size that can be received. On return, len will be set
 * to the event size. If the pending event was larger than this size,
 * -EMSGSIZE is returned instead of 0 and the caller should retry with a larger
 * allocated receive length.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.seqno` can be used to form a timeline
 * as event delivery order does not guarantee event creation
 * order. Must be zero in the read request.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.flags` will indicate if a resource was
 * created, destroyed, or if its state changed. Must be zero in the read
 * request.
 *
 * If PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK is set, xe_eudebug
 * will hold the said resource until it is acked by userspace
 * using the acking ioctl with the seqno of the said event.
 *
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_NONE and %PRELIM_DRM_XE_EUDEBUG_EVENT_READ are never
 * delivered: the first is unused and the second is the request type for
 * the read ioctl.
 *
 * :c:member:`prelim_drm_xe_eudebug_event.len` is authoritative for the event that
 * was read, and events may grow fields in later kernels. Step to the next
 * event and skip a type this debugger does not know by @len rather than by
 * the size of the matching struct in the header it was built against.
 */
struct prelim_drm_xe_eudebug_event {
	/** @len: Length */
	__u32 len;

	/** @type: Type */
	__u16 type;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_NONE		0
#define PRELIM_DRM_XE_EUDEBUG_EVENT_READ		1
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM			3
#define PRELIM_DRM_XE_EUDEBUG_EVENT_EXEC_QUEUE		4
#define PRELIM_DRM_XE_EUDEBUG_EVENT_EU_ATTENTION	5
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND		6
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE	8
/* 11 is reserved for PRELIM_DRM_XE_EUDEBUG_EVENT_PAGEFAULT */
#define PRELIM_DRM_XE_EUDEBUG_EVENT_SYNC_HOST		12
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_OP_DEBUG_DATA	14

	/** @flags: Flags */
	__u16 flags;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE		(1 << 0)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_DESTROY		(1 << 1)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_STATE_CHANGE	(1 << 2)
#define PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK		(1 << 3)

	/**
	 * @seqno: Sequence number, for the debugger to construct a timeline.
	 *
	 * Allocated per connection and monotonically increasing, taken at the
	 * point the event is generated rather than when it is queued.
	 *
	 * Event generation is asynchronous: threads in the target produce
	 * events concurrently, so events are not guaranteed to arrive in
	 * seqno order. The numbering may also contain gaps, as a number can
	 * be allocated for an event that is never queued. Neither a lower
	 * seqno arriving after a higher one nor a gap means an event was
	 * lost; if an event cannot be queued the connection is disconnected
	 * instead of silently dropping it.
	 *
	 * Use this to order and correlate the events that have been read,
	 * which is what timeline means here, and to refer back to an earlier
	 * event: %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_UFENCE and
	 * &prelim_drm_xe_eudebug_ack.seqno identify the event they belong to this
	 * way. Do not use it as a delivery order guarantee.
	 */
	__u64 seqno;

	/** @reserved: Reserved field, must be zero. */
	__u64 reserved;
};

/**
 * struct prelim_drm_xe_eudebug_event_vm - VM event
 *
 * VM event is delivered when vm is created or destroyed. Only vms created
 * with %DRM_XE_VM_CREATE_FLAG_FAULT_MODE, the ones debuggable exec queues
 * can run on, are reported; other vms of the target are not visible to the
 * debugger.
 */
struct prelim_drm_xe_eudebug_event_vm {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_handle: unique handle for vm */
	__u64 vm_handle;
};

/**
 * struct prelim_drm_xe_eudebug_event_exec_queue - Exec Queue resource event
 *
 * Resource creation/destruction event for an Exec Queue. Only queues
 * created with %PRELIM_DRM_XE_EXEC_QUEUE_SET_PROPERTY_EUDEBUG are reported.
 */
struct prelim_drm_xe_eudebug_event_exec_queue {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/**
	 * @vm_handle: the vm handle this exec queue belongs to, or 0 if the
	 * vm was destroyed before this event. A vm can be destroyed while
	 * its exec queues live on, so a destroy event can carry 0 where the
	 * create event carried the vm handle.
	 */
	__u64 vm_handle;

	/** @exec_queue_handle: unique handle for this exec queue */
	__u64 exec_queue_handle;

	/** @engine_class: engine class, a %DRM_XE_ENGINE_CLASS_* value */
	__u32 engine_class;

	/** @width: width of exec queue, how many lrcs (handles) it has */
	__u32 width;

	/** @lrc_handle: array of lrc handles */
	__u64 lrc_handle[] __counted_by(width);
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind - VM Bind Event
 *
 * When the client (debuggee) calls the vm_bind_ioctl with the
 * DRM_XE_VM_BIND_OP_[ADD|REMOVE]_DEBUG_DATA operation, the following event
 * sequence will be created (for the debugger)::
 *
 *  ┌───────────────────────┐
 *  │  EVENT_VM_BIND        ├──────────────────┬─┬┄┐
 *  └───────────────────────┘                  │ │ ┊
 *      ┌──────────────────────────────────┐   │ │ ┊
 *      │ EVENT_VM_BIND_OP_DEBUG_DATA #1   ├───┘ │ ┊
 *      └──────────────────────────────────┘     │ ┊
 *                      ...                      │ ┊
 *      ┌──────────────────────────────────┐     │ ┊
 *      │ EVENT_VM_BIND_OP_DEBUG_DATA #n   ├─────┘ ┊
 *      └──────────────────────────────────┘       ┊
 *                                                 ┊
 *      ┌┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┐       ┊
 *      ┊ EVENT_UFENCE                     ├┄┄┄┄┄┄┄┘
 *      └┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┄┘
 *
 * Discovery replays the debug data a vm already has the same way: one
 * VM_BIND for the vm, with @flags zero, followed by an
 * EVENT_VM_BIND_OP_DEBUG_DATA with %PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE for each
 * entry, as if a single bind had added them all.
 *
 * All the events below VM_BIND will reference the VM_BIND
 * they associate with, by field .vm_bind_ref_seqno.
 *
 * EVENT_UFENCE only follows a VM_BIND with
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE set in @flags, which is set
 * when the client attached a sync of type %DRM_XE_SYNC_TYPE_USER_FENCE to
 * its vm_bind_ioctl(). The user fence of a bind without debug data
 * operations, which sends no VM_BIND, is neither reported nor held.
 * EVENT_UFENCE is not sent, even with the flag set, if the
 * vm_bind_ioctl() fails after the ops were executed and the fence is
 * never signalled.
 *
 * When EVENT_UFENCE is sent by the driver, all the operations of the
 * original vm_bind_ioctl() have completed, not only its debug data ones.
 * Memory in a debug data [addr, range] is then present, and accessible
 * through PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN, if this bind or an earlier one
 * mapped it. Accessing it before the related EVENT_UFENCE leads to
 * undefined results, as bind operations are asynchronous and the backing
 * storage might not be there yet when VM_BIND is received.
 *
 * Client's UFENCE sync will be held by the driver: client's
 * drm_xe_wait_ufence will not complete and the value of the ufence
 * won't appear until ufence is acked by the debugger process calling
 * PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT with the event_ufence.base.seqno.
 * This will signal the fence, .value will update and the wait will
 * complete allowing the client to continue.
 *
 */
struct prelim_drm_xe_eudebug_event_vm_bind {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_handle: VM handle for this bind */
	__u64 vm_handle;

	/**
	 * @flags: Bind specific flags
	 *
	 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE: the bind has a user
	 * fence attached, so EVENT_UFENCE may follow, see above.
	 */
	__u32 flags;
#define PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE (1 << 0)

	/** @num_bind_ops: How many [ADD|REMOVE]_DEBUG_DATA operations this bind has */
	__u32 num_bind_ops;
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data - VM Bind Op Debug Data Event
 *
 * When the target drm client issues a vm bind, each operation of type
 * %PRELIM_DRM_XE_VM_BIND_OP_ADD_DEBUG_DATA or %PRELIM_DRM_XE_VM_BIND_OP_REMOVE_DEBUG_DATA
 * will generate an event of this type. For reference see
 * :c:type:`prelim_drm_xe_vm_bind_op_ext_debug_data`.
 */
struct prelim_drm_xe_eudebug_event_vm_bind_op_debug_data {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_bind_ref_seqno: Parent :c:member:`prelim_drm_xe_eudebug_event_vm_bind.base.seqno` */
	__u64 vm_bind_ref_seqno;

	/** @addr: Address of the debug data mapping */
	__u64 addr;

	/** @range: Range of the debug data mapping */
	__u64 range;

	/** @flags: Debug data flags */
	__u64 flags;

	/** @offset: Offset into the debug data file */
	__u64 offset;

	/** @reserved: Reserved, always zero */
	__u64 reserved;

	/**
	 * @pseudopath: Pseudopath when
	 * %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is set in @flags, zero
	 * otherwise
	 */
	__u64 pseudopath;

	/**
	 * @pathname: Path to the debug data file
	 *
	 * Present only when %PRELIM_DRM_XE_VM_BIND_DEBUG_DATA_FLAG_PSEUDO is not
	 * set in @flags, and covered by
	 * :c:member:`prelim_drm_xe_eudebug_event.len` rather than by a fixed size:
	 * the event is as long as the path it carries. The path is NUL
	 * terminated and the terminator is included in @len, which may then
	 * be padded with further zeroes to keep the event size aligned, so
	 * read it as a string rather than taking the whole tail of the
	 * event as the name.
	 */
	char pathname[];
};

/**
 * struct prelim_drm_xe_eudebug_event_vm_bind_ufence - User Fence Event
 *
 * Delivered when the operations of a vm bind reported as a
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND with
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_VM_BIND_FLAG_UFENCE have completed, before the
 * client's user fence for that bind is signalled. See
 * :c:type:`prelim_drm_xe_eudebug_event_vm_bind`. This event will have
 * %PRELIM_DRM_XE_EUDEBUG_EVENT_CREATE and %PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK set in
 * :c:member:`prelim_drm_xe_eudebug_event.flags` and upon receiving this event
 * you need to ack it with PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT, see
 * :c:type:`prelim_drm_xe_eudebug_ack`.
 */
struct prelim_drm_xe_eudebug_event_vm_bind_ufence {
	/** @base: Base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @vm_bind_ref_seqno: Parent :c:member:`prelim_drm_xe_eudebug_event_vm_bind.base.seqno` */
	__u64 vm_bind_ref_seqno;
};

/**
 * struct prelim_drm_xe_eudebug_ack - Deliver ack for an event
 *
 * If event base.flags has PRELIM_DRM_XE_EUDEBUG_EVENT_NEED_ACK set,
 * then the associated resource processing is held for client and
 * thus held for the debugger. In order to release the client,
 * ack needs to be delivered with PRELIM_DRM_XE_EUDEBUG_IOCTL_ACK_EVENT.
 * Each such event is acked once. When the connection is disconnected,
 * including by the debugger closing it, everything still held is
 * released as if acked.
 *
 * The ioctl returns -EINVAL if @seqno is not that of an event waiting for an
 * ack, which includes one already acked, and -ENOTCONN once the
 * connection has been disconnected.
 */
struct prelim_drm_xe_eudebug_ack {
	/** @type: Type, must be zero */
	__u32 type;

	/** @flags: Flags, must be zero */
	__u32 flags;

	/** @seqno: Seqno of event that is to be acked */
	__u64 seqno;

	/** @reserved: Reserved field, must be zero. */
	__u64 reserved;
};

/**
 * struct prelim_drm_xe_eudebug_vm_open - Open a target vm
 *
 * Open target VM for reading and writing with PRELIM_DRM_XE_EUDEBUG_IOCTL_VM_OPEN.
 *
 * File descriptor is returned which can be used with pread and pwrite
 * to inspect and modify the target VM.
 *
 * Multiple operations can be synced with calling fsync(fd). The
 * fsync will time out if the VM can't be guaranteed to be in sync, see
 * @timeout_ns. Caller should re-read the state with pread again.
 *
 * pread() and pwrite() take a vm address as the offset. Like accesses
 * through ptrace, a transfer carries on across adjacent mappings. It
 * comes back short where it reaches an address no mapping covers, or
 * where an access fails after some bytes were already transferred.
 * Errors worth telling apart:
 *
 * - -EINVAL if no mapping of this vm covers the offset, or the vm handle
 *   has gone. Retrying does not help until the target binds the range.
 *   Mappings whose backing store the CPU cannot reach, such as imported
 *   dma-bufs, fail with -EINVAL as well, as do buffer objects the target
 *   marked purgeable (DONTNEED) or the kernel already purged.
 * - -EINTR if the wait for the backing store to be ready was interrupted.
 * - -ENOTCONN if the debug target is gone.
 * - -ESRCH if the mapping is a userptr whose address space can no longer
 *   be reached.
 * - -ENOSPC from pwrite() at an offset at or past the end of the vm.
 *   pread() returns 0 there.
 * - -ENOMEM, -EFAULT, -EIO or -ENODATA if a bounce buffer could not be
 *   allocated, the user buffer is bad, or the backing store could not
 *   be accessed.
 * - -ECANCELED if the device is wedged, and -ENODEV if it is gone.
 * - -ETIMEDOUT from fsync() if the flush did not complete within
 *   @timeout_ns. The vm may be out of sync, so pread() again.
 *
 */
struct prelim_drm_xe_eudebug_vm_open {
	/** @extensions: Reserved for future extensions, must be zero */
	__u64 extensions;

	/** @vm_handle: handle of vm to be accessed */
	__u64 vm_handle;

	/** @flags: flags, must be zero */
	__u64 flags;

	/**
	 * @timeout_ns: Timeout value in nanoseconds
	 *
	 * Bounds each hardware wait of an fsync() on the returned fd.
	 * fsync() flushes, and waits on, every engine that supports
	 * debugging in turn, so one call can take a multiple of this value.
	 * The flush waits on hardware while holding a device wide lock, so
	 * the value is capped: anything above 10 seconds is rejected with
	 * -EINVAL. 0 selects the cap. The value is rounded up to
	 * microseconds.
	 */
	__u64 timeout_ns;
};

/**
 * struct prelim_drm_xe_eudebug_eu_control - Control EU states
 *
 * Issue commands to execution units in hardware.
 *
 * With PRELIM_DRM_XE_EUDEBUG_IOCTL_EU_CONTROL debugger can
 * interrupt all threads on execution units, query thread
 * state and resume execution.
 *
 * :c:member:`prelim_drm_xe_eudebug_eu_control.seqno`
 * will be updated to the timeline point when
 * the command was issued.
 *
 * :c:member:`prelim_drm_xe_eudebug_eu_control.cmd` can
 * be following:
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL*
 *  will instruct hardware to stop all threads on EUs
 *  for exec_queue:lrc. This command takes no bitmask, so
 *  :c:member:`prelim_drm_xe_eudebug_eu_control.bitmask_size`
 *  must be set to zero. From Xe3p the GuC may refuse to
 *  interrupt a context it has not run yet, which fails
 *  with -EINVAL and can be retried.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED*
 *  returns the bitmask for threads that are
 *  in so called attention state. Not supported from
 *  Xe3p, where it fails with -EINVAL.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME*
 *  resumes the threads whose bit is set in the bitmask.
 *  From Xe3p it resumes all stopped threads of the
 *  exec_queue:lrc, the bitmask is ignored and
 *  :c:member:`prelim_drm_xe_eudebug_eu_control.bitmask_size`
 *  is set to zero on return.
 *
 * *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK*
 *  unlocks the threads stopped with
 *  *PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL*.
 *  Supported from Xe3p only, fails with -EINVAL before.
 */
struct prelim_drm_xe_eudebug_eu_control {
	/** @cmd: Command for execution units */
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_INTERRUPT_ALL	0
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_STOPPED		1
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_RESUME		2
#define PRELIM_DRM_XE_EUDEBUG_EU_CONTROL_CMD_UNLOCK		3
	__u32 cmd;

	/** @flags: Flags, must be set to zero */
	__u32 flags;

	/** @seqno: Seqno, must be set to zero */
	__u64 seqno;

	/** @exec_queue_handle: Exec queue handle for the command */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the command */
	__u64 lrc_handle;

	/** @reserved: Reserved field, must be set to zero */
	__u32 reserved;

	/**
	 * @bitmask_size: Bitmask size in bytes
	 *
	 * Only the leading bytes that fit are used. If this differs from
	 * the size the hardware bitmask needs, it is overwritten with that
	 * size on return, so a short buffer can be grown and the command
	 * retried. RESUME does not take a short buffer: it fails with
	 * -EINVAL and resumes nothing, but still reports the size.
	 */
	__u32 bitmask_size;

	/** @bitmask_ptr: Bitmask pointer, each bit is one thread */
	__u64 bitmask_ptr;
};

/**
 * struct prelim_drm_xe_eudebug_event_eu_attention - EU Attention Event
 *
 * Whenever there is any thread in halted/attentions state, this
 * event will be delivered. The event will be delivered periodically
 * until there are no attentions detected.
 *
 */
struct prelim_drm_xe_eudebug_event_eu_attention {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @exec_queue_handle: Exec queue handle for the attentions */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the attentions */
	__u64 lrc_handle;

	/**
	 * @flags: Reserved for future use, reads as zero
	 *
	 * Event wide flags are carried in
	 * :c:member:`prelim_drm_xe_eudebug_event_eu_attention.base`.
	 */
	__u32 flags;

	/** @bitmask_size: Bitmask size in bytes for bitmask[] */
	__u32 bitmask_size;

	/**
	 * @bitmask: Attention bits, one per thread
	 *
	 * @bitmask_size is always a multiple of 4, and the array is 8 byte
	 * aligned within the event, so it can be scanned as u32 or u64
	 * words instead of byte at a time. The content is hardware register
	 * state in native endianness.
	 */
	__u8 bitmask[];
};

/**
 * struct prelim_drm_xe_eudebug_event_sync_host - SYNC_HOST
 *
 * This message delivers information that for given @exec_queue_handle and
 * @lrc_handle Thread(s) has been stopped due to breakpoint, interrupt,
 * pagefault or exception. Unlike attention event, which is state triggered,
 * this event is generated only on state transition. Therefore, one or few
 * events may arrive and after that no future reminders about stopped threads
 * shall be expected.
 */
struct prelim_drm_xe_eudebug_event_sync_host {
	/** @base: base event */
	struct prelim_drm_xe_eudebug_event base;

	/** @exec_queue_handle: Exec queue handle for the sync_host */
	__u64 exec_queue_handle;

	/** @lrc_handle: LRC handle for the sync_host */
	__u64 lrc_handle;
};


#endif /* _XE_DRM_PRELIM_H_ */
