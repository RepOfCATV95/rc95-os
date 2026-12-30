/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security Quality of Service (SQoS) implementation support
 * COPYRIGHT:   Copyright David Welch <welch@cwcom.net>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* FUNCTIONS *******************************************************************/

/**
 * @brief
 * Captures the security quality of service data given the object
 * attributes from an object.
 *
 * @param[in] ObjectAttributes
 * Attributes of an object where SQOS is to be retrieved. If the caller
 * doesn't fill object attributes to the function, it automatically assumes
 * SQOS is not present, or if, there's no SQOS present in the object attributes list
 * of the object itself.
 *
 * @param[in] AccessMode
 * Processor access mode.
 *
 * @param[in] PoolType
 * The pool type for the captured SQOS to be used for allocation.
 *
 * @param[in] CaptureIfKernel
 * Capture access condition. To be set to TRUE if the capture is done within the kernel,
 * FALSE if the capture is done in a kernel mode driver or user mode otherwise.
 *
 * @param[out] CapturedSecurityQualityOfService
 * The captured SQOS data from the object.
 *
 * @param[out] Present
 * Returns TRUE if SQOS is present in an object, FALSE otherwise. FALSE is also immediately
 * returned if no object attributes is given to the call.
 *
 * @return
 * STATUS_SUCCESS if SQOS from the object has been fully and successfully captured. STATUS_INVALID_PARAMETER
 * if the caller submits an invalid object attributes list. STATUS_INSUFFICIENT_RESOURCES if the function has
 * failed to allocate some resources in the pool for the captured SQOS. A failure NTSTATUS code is returned
 * otherwise.
 */
NTSTATUS
NTAPI
SepCaptureSecurityQualityOfService(
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ POOL_TYPE PoolType,
    _In_ BOOLEAN CaptureIfKernel,
    _Out_ PSECURITY_QUALITY_OF_SERVICE *CapturedSecurityQualityOfService,
    _Out_ PBOOLEAN Present)
{
    PSECURITY_QUALITY_OF_SERVICE CapturedQos, SourceQos;
    OBJECT_ATTRIBUTES SafeAttributes;
    SECURITY_QUALITY_OF_SERVICE SafeQos;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    ASSERT(CapturedSecurityQualityOfService);
    ASSERT(Present);
    *CapturedSecurityQualityOfService = NULL;
    *Present = FALSE;

    if (!ObjectAttributes)
        return STATUS_SUCCESS;

    /* Read both user-controlled structures exactly once, after probing.
     * Never validate one pointer and copy from a subsequently reread one. */
    _SEH2_TRY
    {
        if (AccessMode != KernelMode)
            ProbeForRead(ObjectAttributes, sizeof(SafeAttributes), sizeof(ULONG));
        RtlCopyMemory(&SafeAttributes, ObjectAttributes, sizeof(SafeAttributes));
        if (SafeAttributes.Length != sizeof(SafeAttributes))
            Status = STATUS_INVALID_PARAMETER;
        else if (SafeAttributes.SecurityQualityOfService)
        {
            SourceQos = SafeAttributes.SecurityQualityOfService;
            if (AccessMode != KernelMode)
                ProbeForRead(SourceQos, sizeof(SafeQos), sizeof(ULONG));
            RtlCopyMemory(&SafeQos, SourceQos, sizeof(SafeQos));
            if (SafeQos.Length != sizeof(SafeQos) ||
                SafeQos.ImpersonationLevel < SecurityAnonymous ||
                SafeQos.ImpersonationLevel > SecurityDelegation ||
                (SafeQos.ContextTrackingMode != SECURITY_STATIC_TRACKING &&
                 SafeQos.ContextTrackingMode != SECURITY_DYNAMIC_TRACKING))
                Status = STATUS_INVALID_PARAMETER;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status) || !SafeAttributes.SecurityQualityOfService)
        return Status;

    if (AccessMode == KernelMode && !CaptureIfKernel)
        CapturedQos = SafeAttributes.SecurityQualityOfService;
    else
    {
        CapturedQos = ExAllocatePoolWithTag(PoolType, sizeof(SafeQos), TAG_QOS);
        if (!CapturedQos)
            return STATUS_INSUFFICIENT_RESOURCES;
        RtlCopyMemory(CapturedQos, &SafeQos, sizeof(SafeQos));
    }

    *CapturedSecurityQualityOfService = CapturedQos;
    *Present = TRUE;
    return Status;
}

/**
 * @brief
 * Releases (frees) the captured SQOS data from an object in the memory pool.
 *
 * @param[in] CapturedSecurityQualityOfService
 * The captured SQOS data to be released.
 *
 * @param[in] AccessMode
 * Processor access mode.
 *
 * @param[in] CaptureIfKernel
 * Capture access condition. To be set to TRUE if the capture is done within the kernel,
 * FALSE if the capture is done in a kernel mode driver or user mode otherwise.
 *
 * @return
 * Nothing.
 */
VOID
NTAPI
SepReleaseSecurityQualityOfService(
    _In_opt_ PSECURITY_QUALITY_OF_SERVICE CapturedSecurityQualityOfService,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ BOOLEAN CaptureIfKernel)
{
    PAGED_CODE();

    if (CapturedSecurityQualityOfService != NULL &&
        (AccessMode != KernelMode || CaptureIfKernel))
    {
        ExFreePoolWithTag(CapturedSecurityQualityOfService, TAG_QOS);
    }
}

/* EOF */
