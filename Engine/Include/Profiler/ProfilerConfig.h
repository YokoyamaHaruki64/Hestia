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
#define HESTIA_PROFILER_ENABLED HESTIA_EDITOR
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

#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_TIMING
#define HE_PROFILE_SUBMIT_PASS_TIMES(times) ::Hestia::Profiler::SubmitRenderPassTimes(times)
#else
#define HE_PROFILE_SUBMIT_PASS_TIMES(times) ((void)0)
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

// recorder の CommandList に区間を記録する。省略可能な第4引数は親の区間の添字
#if HESTIA_PROFILER_ENABLED && HESTIA_PROFILE_GPU
#define HE_PROFILE_GPU_SCOPE(recorder, ...) \
    const ::Hestia::DX12Frames::GpuScope HE_PROFILE_JOIN(heGpuScope, __COUNTER__){recorder, __VA_ARGS__}
#else
#define HE_PROFILE_GPU_SCOPE(recorder, ...) ((void)0)
#endif

#endif // _PROFILER_CONFIG_H_
