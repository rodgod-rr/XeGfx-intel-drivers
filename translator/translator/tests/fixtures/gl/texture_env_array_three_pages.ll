; ModuleID = 'nvmtl-air'
source_filename = "text_page"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.7.0"

%struct.Out = type { <4 x float> }
%struct.In = type { i32, <2 x float> }
%struct.Envs = type { %"struct.metal::array.1" }
%"struct.metal::array.1" = type { [3 x %struct.Env] }
%struct.Env = type { ptr, ptr }
%"struct.metal::sampler" = type { ptr addrspace(2) }
%"struct.metal::texture2d" = type { ptr addrspace(1) }

; Function Attrs: convergent mustprogress nofree nounwind willreturn
define <{ <4 x float> }> @text_page(i32 %i.0, <2 x float> %i.1, ptr byval([3 x ptr addrspace(1)]) %t, ptr byval([3 x ptr addrspace(2)]) %s) local_unnamed_addr #0 {
entry:
  %retval = alloca %struct.Out, align 16
  %i = alloca %struct.In, align 8
  %e = alloca %struct.Envs, align 8
  %page = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 0
  store i32 %i.0, ptr %page, align 8, !tbaa !22
  %uv = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 1
  store <2 x float> %i.1, ptr %uv, align 8, !tbaa !27
  %0 = bitcast ptr %e to ptr
  call void @llvm.lifetime.start.p0(i64 48, ptr nonnull %0) #4
  %1 = bitcast ptr %e to ptr
  store ptr %t, ptr %1, align 8, !tbaa !28
  %smp = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 0, i32 1
  %2 = bitcast ptr %smp to ptr
  store ptr %s, ptr %2, align 8, !tbaa !31
  %arrayidx.i24 = getelementptr inbounds [3 x ptr addrspace(1)], ptr %t, i64 0, i64 1
  %texture10 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 1, i32 0
  %3 = bitcast ptr %texture10 to ptr
  store ptr %arrayidx.i24, ptr %3, align 8, !tbaa !28
  %arrayidx.i42 = getelementptr inbounds [3 x ptr addrspace(2)], ptr %s, i64 0, i64 1
  %smp14 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 1, i32 1
  %4 = bitcast ptr %smp14 to ptr
  store ptr %arrayidx.i42, ptr %4, align 8, !tbaa !31
  %arrayidx.i = getelementptr inbounds [3 x ptr addrspace(1)], ptr %t, i64 0, i64 2
  %texture18 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 2, i32 0
  %5 = bitcast ptr %texture18 to ptr
  store ptr %arrayidx.i, ptr %5, align 8, !tbaa !28
  %arrayidx.i40 = getelementptr inbounds [3 x ptr addrspace(2)], ptr %s, i64 0, i64 2
  %smp22 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 2, i32 1
  %6 = bitcast ptr %smp22 to ptr
  store ptr %arrayidx.i40, ptr %6, align 8, !tbaa !31
  call fastcc void @_ZL4pickR3OutR2InR4Envs(ptr noundef nonnull align 16 dereferenceable(16) %retval, ptr noundef nonnull align 8 dereferenceable(16) %i, ptr noundef nonnull align 8 dereferenceable(48) %e) #5
  call void @llvm.lifetime.end.p0(i64 48, ptr nonnull %0) #4
  %color = getelementptr inbounds %struct.Out, ptr %retval, i64 0, i32 0
  %7 = load <4 x float>, ptr %color, align 16, !tbaa !27
  %8 = insertvalue <{ <4 x float> }> undef, <4 x float> %7, 0
  ret <{ <4 x float> }> %8
}

; Function Attrs: convergent mustprogress nofree noinline nounwind willreturn
define internal fastcc void @_ZL4pickR3OutR2InR4Envs(ptr noundef nonnull writeonly align 16 captures(none) dereferenceable(16) %o, ptr noundef nonnull readonly align 8 captures(none) dereferenceable(16) %i, ptr noundef nonnull readonly align 8 captures(none) dereferenceable(48) %e) unnamed_addr #1 {
entry:
  %color = getelementptr inbounds %struct.Out, ptr %o, i64 0, i32 0
  store <4 x float> zeroinitializer, ptr %color, align 16, !tbaa !27
  %page = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 0
  %0 = load i32, ptr %page, align 8, !tbaa !22
  switch i32 %0, label %if.end33 [
    i32 0, label %if.then
    i32 1, label %if.then7
    i32 2, label %if.then21
  ]

if.then:                                          ; preds = %entry
  %texture = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 0, i32 0
  %1 = load ptr, ptr %texture, align 8, !tbaa !28
  %smp = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 0, i32 1
  %2 = load ptr, ptr %smp, align 8, !tbaa !31
  %agg.tmp.sroa.0.0..sroa_idx = getelementptr inbounds %"struct.metal::sampler", ptr %2, i64 0, i32 0
  %agg.tmp.sroa.0.0.copyload = load ptr addrspace(2), ptr %agg.tmp.sroa.0.0..sroa_idx, align 8, !tbaa.struct !32
  %uv = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 1
  %3 = load <2 x float>, ptr %uv, align 8, !tbaa !27
  %t.i58 = getelementptr inbounds %"struct.metal::texture2d", ptr %1, i64 0, i32 0
  %4 = load ptr addrspace(1), ptr %t.i58, align 8, !tbaa !35
  %5 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly captures(none) %4, ptr addrspace(2) readonly captures(none) %agg.tmp.sroa.0.0.copyload, <2 x float> %3, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0) #6
  %6 = extractvalue { <4 x float>, i8 } %5, 0
  store <4 x float> %6, ptr %color, align 16, !tbaa !27
  br label %if.end33

if.then7:                                         ; preds = %entry
  %texture10 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 1, i32 0
  %7 = load ptr, ptr %texture10, align 8, !tbaa !28
  %smp14 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 1, i32 1
  %8 = load ptr, ptr %smp14, align 8, !tbaa !31
  %agg.tmp11.sroa.0.0..sroa_idx = getelementptr inbounds %"struct.metal::sampler", ptr %8, i64 0, i32 0
  %agg.tmp11.sroa.0.0.copyload = load ptr addrspace(2), ptr %agg.tmp11.sroa.0.0..sroa_idx, align 8, !tbaa.struct !32
  %uv15 = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 1
  %9 = load <2 x float>, ptr %uv15, align 8, !tbaa !27
  %t.i57 = getelementptr inbounds %"struct.metal::texture2d", ptr %7, i64 0, i32 0
  %10 = load ptr addrspace(1), ptr %t.i57, align 8, !tbaa !35
  %11 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly captures(none) %10, ptr addrspace(2) readonly captures(none) %agg.tmp11.sroa.0.0.copyload, <2 x float> %9, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0) #6
  %12 = extractvalue { <4 x float>, i8 } %11, 0
  store <4 x float> %12, ptr %color, align 16, !tbaa !27
  br label %if.end33

if.then21:                                        ; preds = %entry
  %texture24 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 2, i32 0
  %13 = load ptr, ptr %texture24, align 8, !tbaa !28
  %smp28 = getelementptr inbounds %struct.Envs, ptr %e, i64 0, i32 0, i32 0, i64 2, i32 1
  %14 = load ptr, ptr %smp28, align 8, !tbaa !31
  %agg.tmp25.sroa.0.0..sroa_idx = getelementptr inbounds %"struct.metal::sampler", ptr %14, i64 0, i32 0
  %agg.tmp25.sroa.0.0.copyload = load ptr addrspace(2), ptr %agg.tmp25.sroa.0.0..sroa_idx, align 8, !tbaa.struct !32
  %uv29 = getelementptr inbounds %struct.In, ptr %i, i64 0, i32 1
  %15 = load <2 x float>, ptr %uv29, align 8, !tbaa !27
  %t.i = getelementptr inbounds %"struct.metal::texture2d", ptr %13, i64 0, i32 0
  %16 = load ptr addrspace(1), ptr %t.i, align 8, !tbaa !35
  %17 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly captures(none) %16, ptr addrspace(2) readonly captures(none) %agg.tmp25.sroa.0.0.copyload, <2 x float> %15, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0) #6
  %18 = extractvalue { <4 x float>, i8 } %17, 0
  store <4 x float> %18, ptr %color, align 16, !tbaa !27
  br label %if.end33

if.end33:                                         ; preds = %if.then21, %if.then7, %if.then, %entry
  ret void
}

; Function Attrs: convergent mustprogress nofree nounwind willreturn memory(argmem: read)
declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly captures(none), ptr addrspace(2) readonly captures(none), <2 x float>, i1, <2 x i32>, i1, float, float, i32) local_unnamed_addr #2

; Function Attrs: nocallback nofree nosync nounwind willreturn memory(argmem: readwrite)
declare void @llvm.lifetime.end.p0(i64 immarg, ptr captures(none)) #3

; Function Attrs: nocallback nofree nosync nounwind willreturn memory(argmem: readwrite)
declare void @llvm.lifetime.start.p0(i64 immarg, ptr captures(none)) #3

attributes #0 = { convergent mustprogress nofree nounwind willreturn "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="64" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #1 = { convergent mustprogress nofree noinline nounwind willreturn "approx-func-fp-math"="true" "frame-pointer"="all" "min-legal-vector-width"="128" "no-builtins" "no-infs-fp-math"="true" "no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" "no-trapping-math"="true" "stack-protector-buffer-size"="8" "unsafe-fp-math"="true" }
attributes #2 = { convergent mustprogress nofree nounwind willreturn memory(argmem: read) }
attributes #3 = { nocallback nofree nosync nounwind willreturn memory(argmem: readwrite) }
attributes #4 = { nounwind }
attributes #5 = { convergent nobuiltin "no-builtins" }
attributes #6 = { convergent nounwind willreturn memory(argmem: read) }

!llvm.module.flags = !{!0, !1, !2, !3, !4, !5, !6, !7}
!llvm.ident = !{!8}
!air.version = !{!9}
!air.language_version = !{!10}
!air.compile_options = !{!11, !12, !13}
!air.fragment = !{!14}

!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 7, !"frame-pointer", i32 2}
!2 = !{i32 7, !"air.max_device_buffers", i32 31}
!3 = !{i32 7, !"air.max_constant_buffers", i32 31}
!4 = !{i32 7, !"air.max_threadgroup_buffers", i32 31}
!5 = !{i32 7, !"air.max_textures", i32 128}
!6 = !{i32 7, !"air.max_read_write_textures", i32 8}
!7 = !{i32 7, !"air.max_samplers", i32 16}
!8 = !{!"Apple metal version 32023.886 (metalfe-32023.886.1)"}
!9 = !{i32 2, i32 8, i32 0}
!10 = !{!"Metal", i32 4, i32 0, i32 0}
!11 = !{!"air.compile.denorms_disable"}
!12 = !{!"air.compile.fast_math_enable"}
!13 = !{!"air.compile.framebuffer_fetch_enable"}
!14 = !{ptr @text_page, !15, !17}
!15 = !{!16}
!16 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!17 = !{!18, !19, !20, !21}
!18 = !{i32 0, !"air.fragment_input", !"generated(4pagei)", !"air.flat", !"air.arg_type_name", !"int", !"air.arg_name", !"page"}
!19 = !{i32 1, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!20 = !{i32 2, !"air.texture", !"air.location_index", i32 0, i32 3, !"air.sample", !"air.arg_type_name", !"array<texture2d<float, sample>, 3>", !"air.arg_name", !"t"}
!21 = !{i32 3, !"air.sampler", !"air.location_index", i32 0, i32 3, !"air.arg_type_name", !"array<sampler, 3>", !"air.arg_name", !"s"}
!22 = !{!23, !24, i64 0}
!23 = !{!"_ZTS2In", !24, i64 0, !25, i64 8}
!24 = !{!"int", !25, i64 0}
!25 = !{!"omnipotent char", !26, i64 0}
!26 = !{!"Simple C++ TBAA"}
!27 = !{!25, !25, i64 0}
!28 = !{!29, !30, i64 0}
!29 = !{!"_ZTS3Env", !30, i64 0, !30, i64 8}
!30 = !{!"any pointer", !25, i64 0}
!31 = !{!29, !30, i64 8}
!32 = !{i64 0, i64 8, !33}
!33 = !{!34, !34, i64 0}
!34 = !{!"__metal_sampler_t", !25, i64 0}
!35 = !{!36, !37, i64 0}
!36 = !{!"_ZTSN5metal9texture2dIfLNS_6accessE0ELNS_16memory_coherenceE0EvEE", !37, i64 0}
!37 = !{!"__metal_texture_2d_t", !25, i64 0}
