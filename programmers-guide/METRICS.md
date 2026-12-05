<!---

Copyright (C) 2023-2026 Intel Corporation

SPDX-License-Identifier: MIT

-->

# GPU Metrics collection in Level Zero

* [Introduction](#Introduction)
* [Dependencies](#Dependencies)
* [Environment Setup](#Environment-Setup)
* [GPU performance metrics](#GPU-Performance-Metrics)
* [EU Stall Sampling](#EU-Stall-Sampling)
* [Limitations](#Limitations)


# Introduction

Implementation independent details of Level-Zero metrics are described in the Level-Zero specification [Metrics Section](https://oneapi-src.github.io/level-zero-spec/level-zero/latest/tools/PROG.html#metrics). This implementation supports Time-based and Event-based sampling. Two domains are supported, one for collecting GPU performance metrics and one for collecting EU stall sampling data (type ZET_METRIC_TYPE_IP).

# Dependencies

Metrics collection depends on:

* Intel(R) Metrics Discovery (MDAPI) - https://github.com/intel/metrics-discovery
* Intel(R) Metrics Library for MDAPI - https://github.com/intel/metrics-library

# Environment Setup

As described in Level-Zero specification [Tools Section](https://oneapi-src.github.io/level-zero-spec/level-zero/latest/tools/PROG.html#environment-variables) environment variable `ZET_ENABLE_METRICS` must be set to 1.

## Linux
Additionally in Linux environment, it is required to disable the kernel module driver performance stream paranoid mode. The exact setting depends on the Kernel Mode Driver (KMD) used by the platform.

For the i915 KMD:

```
 sudo sysctl dev.i915.perf_stream_paranoid=0
```

For the Xe KMD:

```
 sudo sysctl dev.xe.observation_paranoid=0
```

# GPU performance metrics
Level-Zero uses Intel(R) Metrics Discovery (MDAPI) to read GPU metrics for performance analysis. A detailed list of metrics available per platform can be found in the [Metrics Discovery Documentation](https://github.com/intel/metrics-discovery/tree/master/docs).  

# EU Stall Sampling 
HW-assisted EU stall sampling allows statistically correlating Xe-Vector Engine (XVE) stall events to the executed instructions and breaks down the stall events by different stall reasons. Using the Instruction Pointer it is possible to point to the GPU kernel source code line causing the most stalls. 

## Requirements and Limitations
1.	The intermediate language build (SPIR-V) used to build the GPU Kernel must contain debug data. 
2.	Level-Zero modules must be created in Ze Binary format. This is supported in compute-runtime version [22.49.25018.24](https://github.com/intel/compute-runtime/releases) or newer.  
3.	IGALibrary is needed for disassembling GPU Kernel binary. Library is included in [Intel(R) Graphics Compiler](https://github.com/intel/intel-graphics-compiler)

## Collection Instructions
### Register Tracing Epilogs
Using Level-Zero Loader Tracing Layer register epilog callbacks for L0 APIs. See details at https://github.com/oneapi-src/level-zero/blob/master/source/layers/tracing/README.md 
1.	Epilog callback for zeModuleCreate(): 
- In the epilog read the return status of zeModuleCreate() and if executed successfully call zeModuleGetNativeBinary() and store the returned binary. 
- Kernels inside the native module binary are separated in sections and can be extracted with any ELF reading utility. For example with  ```readelf -x .text.<kernelName>```
2.	Epilog callback for zeKernelCreate(): 
- In the epilog use zeDriverGetExtensionFunctionAddress() get the function pointer to the L0 GPU implementation of zexKernelGetBaseAddress().  See details at https://github.com/intel/compute-runtime/blob/master/level_zero/api/driver_experimental/public/zex_module.h and https://github.com/intel/compute-runtime/blob/master/level_zero/doc/experimental_extensions/DRIVER_EXPERIMENTAL_EXTENSIONS.md
- Read the return status of zeKernelCreate() and if executed successfully, call zexKernelGetBaseAddress() and save the load address of the GPU kernel. This is the base virtual address where the kernel is loaded in the GPU memory. This is an example of how the epilog for zeKernelCreate() should look like:

    ```cpp
    void onExitFromzeKernelCreate (ze_kernel_create_params_t* params, ze_result_t result, void* pTracerUserData, void** ppTracerInstanceUserData){

        //zeKernelCreate() was successful
        if (result == ZE_RESULT_SUCCESS) {
            typedef ze_result_t (*pFnzexKernelGetBaseAddress)(ze_kernel_handle_t hKernel, uint64_t *baseAddress);
            pFnzexKernelGetBaseAddress zexKernelGetBaseAddressPointer = nullptr;
            // Handle to the driver must be passed in by the user using tracing pointers
            ze_driver_handle_t hDriver = reinterpret_cast<ze_driver_handle_t> (pTracerUserData);
            ze_result_t internalResult;
            internalResult = zeDriverGetExtensionFunctionAddress(
                hDriver, "zexKernelGetBaseAddress",
                reinterpret_cast<void **>(&zexKernelGetBaseAddressPointer));
            if (internalResult == ZE_RESULT_SUCCESS) {
                uint64_t baseAddress;
                // Recently created kernel taken from the API parameters
                internalResult = zexKernelGetBaseAddressPointer(**params->pphkernel, &baseAddress);
                if (internalResult == ZE_RESULT_SUCCESS) {
                    // Return base address to the caller with the per instance tracing data
                    uint64_t *returnBaseAddress = <uint64_t*> (ppTracerInstanceUserData);
                    *returnBaseAddress = baseAddress;
                }
            }
        }
    }
    ```


### Disassemble GPU Kernel:
1.	Using KernelView class (included in IGALibrary) disassemble the GPU kernel. Details of the class are in [kv.hpp](https://github.com/intel/intel-graphics-compiler)
2.	Store the disassembled GPU kernel code. 

### Metrics collection:
1.	Enumerate available metric groups and query properties for metrics in each group. Match the metric group named "EuStallSampling", which contains the metric "IP" (type ZET_METRIC_TYPE_IP). See high level generic steps at https://oneapi-src.github.io/level-zero-spec/level-zero/latest/tools/PROG.html#enumeration
2.	Open a streamer to collect metrics in "EuStallSampling" metric group.   See high level generic steps at  https://oneapi-src.github.io/level-zero-spec/level-zero/latest/tools/PROG.html#metric-streamer 
3.	Run workload using Level-Zero Core APIs. 
4.	Read metrics data (zetMetricStreamerReadData()) and calculate metrics values  (zetMetricGroupCalculateMultipleMetricValuesExp()).

### Mapping instructions:
1.	Virtual address shift provided in metric "IP": 
Due to changes in behavior in different platforms, different calculation APIs have different behaviors:
    - zetMetricGroupCalculateMetricValues() will require shifting bits to the left, to match the size 
    provided by zexKernelGetBaseAddress().
    - zetMetricGroupCalculateMultipleMetricValuesExp():
        - Version 1.0 requires shifting left 
        - Version 1.1 does not require shifting bits to the left. 
NOTE: zetIntelMetricTypeIpBitsExp() returns zet_intel_metric_type_ip_bits_exp_t that provides the above information.
2.	The difference between the instruction virtual address (returned by metric IP) and the base address can be used as the offset into the disassembled binary to find the instruction producing the stall. 
3.	Having the GPU kernel instruction identified it is possible to map it to the source code using readelf utility to dump the debug data: ``` readelf --debug-dump=decodedline <path/to/binary> ```

### Stall reasons
Metric group named "EuStallSampling" includes one metric named "IP" (type ZET_METRIC_TYPE_IP) which contains the VA of the instruction being executed by the EU. Additionally, the metric groups includes the list of possible reasons in which the EU is at the moment of being scanned. Which, include ACTIVE (Actively executing in at least one pipeline) and different stall reasons that may vary according to the platform being used. Details of each stall reason can be seen by retrieving the list of metrics in the group (zetMetricGet()) and querying the metric properties of each (zetMetricGetProperties()).

# Limitations

## EU Stall Sampling 
* Does not support streamer markers
* The inherent nature of the samples only make sense for Time-based sampling. Therefore, Event-based sampling is not supported. 

## GPU performance metrics
* To obtain the most recent metric values using Time-based sampling, it is necessary to read all metrics reports from the hardware buffer and calculate them all. This may be costly operation if the hardware buffer is not read at frequent intervals. Therefore, it is recommended to call zetMetricStreamerReadData() at a time interval that does not require processing big number of reports. This can be calculated based on the sampling rate decided when opening the metrics streamer (zet_metric_streamer_desc_t.samplingPeriod).

## notifyEveryNReports
* Linux support for notifyEveryNReports on performance metrics will always return true when one metric report is available.
