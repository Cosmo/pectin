; Texture calls that return the texel alone, without the residency byte beside it, as in libraries
; built for older Metal versions, for test_texel.c.
target triple = "air64_v29-apple-macosx27.2.0"

declare <4 x float> @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
declare <4 x float> @air.gather_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i32, i32)
declare <4 x float> @air.read_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, i32, i32)

define void @texel_sample(ptr addrspace(1) %t, ptr addrspace(2) %s, ptr addrspace(1) %out) {
  %v = call <4 x float> @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> zeroinitializer, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.0, float 0.0, i32 0)
  store <4 x float> %v, ptr addrspace(1) %out, align 16
  ret void
}

define void @texel_gather(ptr addrspace(1) %t, ptr addrspace(2) %s, ptr addrspace(1) %out) {
  %v = call <4 x float> @air.gather_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <2 x float> zeroinitializer, i1 true, <2 x i32> zeroinitializer, i32 0, i32 0)
  store <4 x float> %v, ptr addrspace(1) %out, align 16
  ret void
}

define void @texel_read(ptr addrspace(1) %t, ptr addrspace(2) %s, ptr addrspace(1) %out) {
  %v = call <4 x float> @air.read_texture_2d.v4f32(ptr addrspace(1) %t, <2 x i32> zeroinitializer, i32 0, i32 0)
  store <4 x float> %v, ptr addrspace(1) %out, align 16
  ret void
}

!air.kernel = !{!5, !6, !7}
!0 = !{}
!1 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>"}
!2 = !{i32 1, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler"}
!3 = !{i32 2, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4"}
!4 = !{!1, !2, !3}
!5 = !{ptr @texel_sample, !0, !4}
!6 = !{ptr @texel_gather, !0, !4}
!7 = !{ptr @texel_read, !0, !4}
