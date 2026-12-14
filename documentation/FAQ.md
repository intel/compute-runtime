<!---

Copyright (C) 2018-2026 Intel Corporation

SPDX-License-Identifier: MIT

-->

# Frequently asked questions

For OpenCL specific questions,
see the [OpenCL FAQ](https://github.com/intel/compute-runtime/blob/master/opencl/doc/FAQ.md).

## OS support

### Which Linux versions does NEO support?

NEO should work on any modern Linux distribution (i.e. Ubuntu, Fedora, etc.)
with default / stock configuration (no kernel patches), assuming the underlying
kernel's drm subsystem is 4.7 or higher. Newer platforms will require a kernel version
that provides support for that platform (e.g. Coffee Lake requires kernel 4.14 or higher).

Our default (most frequent) validation config is currently Ubuntu 22.04 LTS (as of Q3'22).

There are no plans for proactive enabling and distro adoption except for Ubuntu. We are open to accepting contributions (pull requests) that unblock support. 

### Does NEO support Microsoft Windows?

Our closed-source driver for Windows is using the same codebase. At this time,
we do not support compilation of the stack for Windows. It is our long-term
intention to offer that option.

### Does NEO support Windows Subsystem for Linux (WSL)?

See [WSL.md](https://github.com/intel/compute-runtime/blob/master/documentation/WSL.md).

### Why is the feature set different in latest Windows driver vs. latest NEO on github?

Our Windows release process takes up to several weeks before drivers are available through intel.com
and/or Windows update. Features available in github will be available on Windows later.

Note: Older platforms (e.g. Broadwell) are considered to be in maintenance mode for Windows.

### How can I enable reading debug environment variables on Linux release builds?

Reading of debug environment variables on Linux release builds can be enabled by specifying
`NEOReadDebugKeys` environment variable with a value of 1.

E.g. to rebuild precompiled kernels you need to set both `RebuildPrecompiledKernels`
and `NEOReadDebugKeys` to a value of 1.

List of all debug keys (available only when `NEOReadDebugKeys=1` on release builds) can be found
[here](https://github.com/intel/compute-runtime/blob/master/shared/source/debug_settings/debug_variables_base.inl).

Each variable is looked up with a prefix that depends on which binary is reading it: the OpenCL
driver tries `NEO_OCL_`, then `NEO_`, then a bare (unprefixed) name; the Level Zero driver tries
`NEO_L0_`, then `NEO_`, then a bare name; **ocloc only tries `NEO_OCLOC_` and has no bare-name
fallback**.

Release variables (always readable, not gated by `NEOReadDebugKeys`, same per-binary prefixing
described above) are listed
[here](https://github.com/intel/compute-runtime/blob/master/shared/source/debug_settings/release_variables_base.inl).

A `neo.config`/`igdrcl.config` settings file placed in the working directory, if present, replaces
the registry (Windows) or the environment (Linux) as the primary source - once such a file exists,
the registry is never consulted at all, on either platform. Keys in the file may be written with the
same per-binary prefixes. This lookup is unconditional in both debug and release driver builds. For
release variables the file takes precedence only for the keys it actually contains - a release
variable the file does not mention still falls back to the environment. Debug variables behave
differently: an existing settings file, even an empty one, disables environment reads for them
entirely, so a debug key absent from the file falls back to its built-in default.

Plain OS/spec environment variables that must always come from the real process environment
(e.g. `HOME`, `XDG_CACHE_HOME`, compiler cache configuration) are looked up by their exact external
name, never overridable by a settings file, and are listed
[here](https://github.com/intel/compute-runtime/blob/master/shared/source/debug_settings/env_variables_base.inl).
Level Zero spec/experimental variables such as `ZE_AFFINITY_MASK` and `ZET_ENABLE_PROGRAM_DEBUGGING`,
along with a handful of `NEO_`-prefixed release variables (e.g. `NEO_CAL_ENABLED`), are release
variables (see above), not part of this list, even though their names look like plain environment
variables. They follow the same rule as every other release variable: a settings file takes
precedence if it holds the key, otherwise the environment is used.

## Platform support

### Which Intel platforms are supported by the driver?

See [README.md](https://github.com/intel/compute-runtime/blob/master/README.md).

### How can I check that my specific device is supported by the driver?

To check support for any device, you can follow these steps:
1. Go to [Ark]( https://ark.intel.com) and find your Device ID
1. Check if this Device ID is enumerated in the
[supported device list](https://github.com/intel/compute-runtime/blob/master/shared/source/dll/devices/devices_base.inl)

### When will support for platform X be added?

We will start adding platform support after platform is disclosed by Intel.
It is our intention to offer full support ahead of platform's market availability.

### Why am I seeing "Resizable BAR not detected" warning and the GPU driver is not working?

If you encounter the warning:
```
WARNING: Resizable BAR not detected for device 0000:XX:00.0
```

**Note**: In older driver versions, this warning may have been displayed as `WARNING: Small BAR detected for device 0000:XX:00.0`. Both messages indicate the same underlying issue - Resizable BAR is not enabled on your system.

And observe symptoms such as:
- `clinfo` reporting `Number of platforms: 0`
- GPU not being available for compute workloads
- Driver refusing to initialize

This behavior is **expected and by design**. The GPU driver intentionally does not initialize when Resizable BAR is not detected to avoid providing a subpar user experience.

#### What is Resizable BAR?

Resizable BAR (Base Address Register) is a PCI Express feature that allows the CPU to access the entire GPU memory, rather than being limited to a small memory window (typically 256MB). Without Resizable BAR enabled:
- The driver has restricted access to GPU memory
- Performance is significantly degraded
- Some features may not function correctly
- The overall compute experience is suboptimal

#### Platform-Specific Requirements

**Platforms using the xe-kmd module:**

At this time, the GPU driver **does not support configurations without Resizable BAR** when using the xe-kmd module. The GPU driver will not function if Resizable BAR is not enabled. This is a **known limitation** for platforms using this driver stack.

To enable GPU driver support, you must enable Resizable BAR in your system BIOS/UEFI.

**Other Intel platforms:**

Enabling Resizable BAR is strongly recommended for optimal performance and full feature support. The driver intentionally prevents initialization when Resizable BAR is not detected to ensure users have the best possible experience.

#### How to Enable Resizable BAR

To resolve this issue, you need to enable Resizable BAR in your system BIOS/UEFI settings. This typically requires enabling both "Above 4G Decoding" and "Resizable BAR" (also called "Re-Size BAR Support") options.

For detailed step-by-step instructions on how to enable Resizable BAR, please refer to the following Intel support articles:
- [Resizable BAR Support for Intel Graphics](https://www.intel.com/content/www/us/en/support/articles/000090831/graphics.html)
- [Resizable BAR for Intel Arc Graphics](https://www.intel.com/content/www/us/en/support/articles/000091128/graphics/intel-arc-dedicated-graphics-family.html)
- [Resizable BAR for Intel Arc Pro Graphics](https://www.intel.com/content/www/us/en/support/articles/000099073/graphics.html)

**Note**: Some older systems or motherboards may not support Resizable BAR. Check your motherboard manufacturer's website for compatibility information and available BIOS updates.

If you continue to experience issues after enabling Resizable BAR, please consult your system or motherboard documentation, or contact your system manufacturer for assistance.

#### Systems without a Resizable BAR option in the BIOS/UEFI

If your system BIOS/UEFI has no Resizable BAR option and no BIOS/UEFI update is available, you may find third-party tools that enlarge the BAR during boot. One example is [arc-rebar](https://github.com/RodBurlamaqui/Intel-ARC-Rebar), an independent open-source project, not affiliated with Intel.

In limited internal testing on a single configuration (an Intel Arc B580 on one older system with no Resizable BAR option, running Ubuntu 24.04 with the xeKMD kernel driver), the tool enlarged the BAR from 256 MB to 16 GB in 6 of 6 boots. The GPU was then detected by OpenCL and Level Zero, host-device copies were correct, and the ze_peak bandwidth, FP32, FP16, INT32 and kernel latency tests passed. These results may not apply to other hardware, BIOS/UEFI versions, operating systems or driver versions.

Such tools change low-level system configuration and can cause system instability, loss of display output or data loss. If you choose to try one, you do so at your own risk, and you should back up your data first. The tool is distributed under its own license terms, which may restrict its use (for example, to non-commercial use); read and comply with them. For questions about the tool or its licensing, contact its author.

The supported configuration is Resizable BAR enabled in the system BIOS/UEFI. With the xeKMD kernel driver, the driver does not initialize a discrete GPU without Resizable BAR, so if you remove such a tool, the discrete GPU stops working entirely for compute workloads. If you see a problem only while such a tool is in use, remove it and reproduce the problem with Resizable BAR enabled in the BIOS/UEFI before reporting an issue.

Intel does not develop, maintain, validate or support this tool, and it is mentioned here for information only. This is not an endorsement or recommendation of the tool, and not a statement about Intel product warranty or support. Intel makes no representation or warranty that the tool will work or is safe on your system, grants no rights to it and takes no responsibility for it.

## Support that will not be added to the NEO driver

There is no plan to provide the following features or support in the NEO driver (due to business reasons):
* non-Intel GPUs
* platforms older than Gen8 (Broadwell) - please use [Beignet driver](https://github.com/intel/beignet)
* sharing with OpenGL / EGL on Linux 

## Capabilities

### How much memory is available to the application? 

Actual available memory should be read from the driver capabilities using the dedicated API. The driver will report available memory depending on the type of graphics device
(discrete vs. integrated) and operating system as follows:
* discrete on Linux - 95% of device memory
* integrated on Linux - 94% of system memory - 450 MB for internal resources
* discrete on Windows - 98% of device memory
* integrated on Windows - 94% of system memory - 450 MB for internal resources

Ignoring these instructions may lead to undefined behavior, including abort.

## Who are we?

The Compute Runtime team is part of AXG SCG (Super Compute Group).

Most of our engineers are located in Poland, United States, and India.
