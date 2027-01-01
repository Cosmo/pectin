; Fragment functions that write to buffers and textures, in the form Apple's compiler gives them.
target triple = "air64_v29-apple-macosx27.2.0"

%Args = type { ptr addrspace(1) }

@__air_sampler_state = internal addrspace(2) constant [2 x i64] [i64 34901797601050697, i64 0], align 8

declare i32 @air.atomic.global.add.u.i32(ptr addrspace(1), i32, i32, i32, i32, i1)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)
declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)

define <4 x float> @position() {
  ret <4 x float> <float 0.0, float 0.0, float 0.5, float 1.0>
}

define <4 x float> @reads(ptr addrspace(1) %in) {
  %v = load float, ptr addrspace(1) %in, align 4
  %r = insertelement <4 x float> splat (float 1.0), float %v, i32 0
  ret <4 x float> %r
}

define <4 x float> @stores(ptr addrspace(1) %out) {
  store i32 1, ptr addrspace(1) %out, align 4
  ret <4 x float> splat (float 1.0)
}

define <4 x float> @counts(ptr addrspace(1) %out) {
  %n = call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %out, i32 1, i32 0, i32 2, i32 0, i1 false)
  ret <4 x float> splat (float 1.0)
}

define <4 x float> @counts_early(ptr addrspace(1) %out) {
  %n = call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %out, i32 1, i32 0, i32 2, i32 0, i1 false)
  ret <4 x float> splat (float 1.0)
}

define <4 x float> @through(ptr addrspace(1) %args) {
  %p = load ptr addrspace(1), ptr addrspace(1) %args, align 8
  store i32 1, ptr addrspace(1) %p, align 4
  ret <4 x float> splat (float 1.0)
}

define <4 x float> @paints(ptr addrspace(1) %t) {
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %t, <2 x i32> zeroinitializer, <4 x float> splat (float 1.0), i32 0, i32 2)
  ret <4 x float> splat (float 1.0)
}

define <4 x float> @samples(ptr addrspace(1) %t) {
  %s = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state, <2 x float> splat (float 0.5), i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  %c = extractvalue { <4 x float>, i8 } %s, 0
  ret <4 x float> %c
}

define <4 x float> @ordered_reads(ptr addrspace(1) %in) {
  %v = load float, ptr addrspace(1) %in, align 4
  %r = insertelement <4 x float> splat (float 1.0), float %v, i32 0
  ret <4 x float> %r
}

define <4 x float> @ordered_stores(ptr addrspace(1) %out) {
  store i32 1, ptr addrspace(1) %out, align 4
  ret <4 x float> splat (float 1.0)
}

!air.vertex = !{!0}
!air.fragment = !{!3, !4, !5, !6, !7, !8, !9, !10, !11}
!air.sampler_states = !{!30}

!0 = !{ptr @position, !1, !{}}
!1 = !{!2}
!2 = !{!"air.position", !"air.arg_type_name", !"float4"}
!3 = !{ptr @reads, !12, !20}
!4 = !{ptr @stores, !12, !21}
!5 = !{ptr @counts, !12, !21}
!6 = !{ptr @counts_early, !12, !21, !"early_fragment_tests"}
!7 = !{ptr @through, !12, !22}
!8 = !{ptr @paints, !12, !23}
!9 = !{ptr @samples, !12, !24}
!10 = !{ptr @ordered_reads, !12, !25}
!11 = !{ptr @ordered_stores, !12, !26}
!12 = !{!13}
!13 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!20 = !{!{i32 0, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float"}}
!21 = !{!{i32 0, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint"}}
!22 = !{!{i32 0, !"air.indirect_buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !28, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"Args"}}
!23 = !{!{i32 0, !"air.texture", !"air.location_index", i32 3, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>"}}
!24 = !{!{i32 0, !"air.texture", !"air.location_index", i32 3, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>"}}
!25 = !{!{i32 0, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.raster_order_group", i32 0, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float"}}
!26 = !{!{i32 0, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.raster_order_group", i32 0, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint"}}
!28 = !{i32 0, i32 8, i32 0, !"uint", !"out", !"air.indirect_argument", !29}
!29 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint"}
!30 = !{!"air.sampler_state", ptr addrspace(2) @__air_sampler_state}
