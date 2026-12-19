/*=============================================================================

 File   : ProfilerConfig.h
 Desc   : Profilerの機能フラグと計測マクロ

------------------------------------------------------------------------------

 Date   : 2026/12/17
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _PROFILER_CONFIG_H_
#define _PROFILER_CONFIG_H_

#ifndef HESTIA_PROFILER_ENABLED
#define HESTIA_PROFILER_ENABLED (HESTIA_EDITOR || HESTIA_TEST)
#endif
#ifndef HESTIA_PROFILE_TIMING
#define HESTIA_PROFILE_TIMING HESTIA_PROFILER_ENABLED
#endif
#ifndef HESTIA_PROFILE_COUNTERS
#define HESTIA_PROFILE_COUNTERS HESTIA_PROFILER_ENABLED
#endif
#ifndef HESTIA_PROFILE_SCOPES
#define HESTIA_PROFILE_SCOPES HESTIA_PROFILE_TIMING
#endif
#ifndef HESTIA_PROFILE_GPU
#define HESTIA_PROFILE_GPU HESTIA_EDITOR
#endif

#define HE_PROFILE_JOIN_IMPL(left, right) left##right
#define HE_PROFILE_JOIN(left, right) HE_PROFILE_JOIN_IMPL(left, right)

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
#define HE_PROFILE_BREAKDOWN(category) \
    const ::Hestia::Profiler::BreakdownScope HE_PROFILE_JOIN(heBreakdown, __COUNTER__){category}
#else
#define HE_PROFILE_BREAKDOWN(category) ((void)0)
#endif

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_SCOPES
#define HE_PROFILE_SCOPE(name) \
    const ::Hestia::Profiler::Scope HE_PROFILE_JOIN(heScope, __COUNTER__){name}
#else
#define HE_PROFILE_SCOPE(name) ((void)0)
#endif

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_COUNTERS
#define HE_PROFILE_RENDER_STATS(name, kind) \
    const ::Hestia::Profiler::RenderStatsScope HE_PROFILE_JOIN(heStats, __COUNTER__){name, kind}
#define HE_PROFILE_RENDER_STATS_TARGET(name, kind, targetKey) \
    const ::Hestia::Profiler::RenderStatsScope HE_PROFILE_JOIN(heStats, __COUNTER__){name, kind, targetKey}
#define HE_PROFILE_SUBMIT_RENDER(counters) ::Hestia::Profiler::SubmitRenderCounters(counters)
#define HE_PROFILE_SUBMIT_CULLING(counters) ::Hestia::Profiler::SubmitCullingCounters(counters)
#else
#define HE_PROFILE_RENDER_STATS(name, kind) ((void)0)
#define HE_PROFILE_RENDER_STATS_TARGET(name, kind, targetKey) ((void)0)
#define HE_PROFILE_SUBMIT_RENDER(counters) ((void)0)
#define HE_PROFILE_SUBMIT_CULLING(counters) ((void)0)
#endif

#if HESTIA_PROFILER_ENABLED && (HESTIA_PROFILE_GPU || HESTIA_TEST)
#define HE_PROFILE_GPU_SCOPE(frames, name, category) \
    const ::Hestia::DX12Frames::GpuScope HE_PROFILE_JOIN(heGpuScope, __COUNTER__){frames, name, category}
#else
#define HE_PROFILE_GPU_SCOPE(frames, name, category) ((void)0)
#endif

#endif // _PROFILER_CONFIG_H_
