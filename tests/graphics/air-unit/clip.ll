; Exercise both clip slots, an integer vertex fetch and a variable bit selection.
target triple = "air64_v29-apple-macosx27.2.0"

declare i32 @air.extract_bits.u.i32(i32, i32, i32)

define <{ <4 x float>, [6 x float] }> @clip_vertex(<4 x float> %p, <2 x i16> %mask) {
  %word = extractelement <2 x i16> %mask, i32 0
  %offset = extractelement <2 x i16> %mask, i32 1
  %u = zext i16 %word to i32
  %v = zext i16 %offset to i32
  %bit = call i32 @air.extract_bits.u.i32(i32 %u, i32 %v, i32 1)
  %limit = uitofp i32 %bit to float
  %x = extractelement <4 x float> %p, i32 0
  %remaining = fsub float %limit, %x
  %a = insertvalue [6 x float] poison, float %x, 0
  %b = insertvalue [6 x float] %a, float %remaining, 1
  %y = extractelement <4 x float> %p, i32 1
  %z = extractelement <4 x float> %p, i32 2
  %top = fsub float %limit, %y
  %far = fsub float %limit, %z
  %c = insertvalue [6 x float] %b, float %y, 2
  %d = insertvalue [6 x float] %c, float %top, 3
  %e = insertvalue [6 x float] %d, float %z, 4
  %f = insertvalue [6 x float] %e, float %far, 5
  %pos = insertvalue <{ <4 x float>, [6 x float] }> poison, <4 x float> %p, 0
  %out = insertvalue <{ <4 x float>, [6 x float] }> %pos, [6 x float] %f, 1
  ret <{ <4 x float>, [6 x float] }> %out
}

define <4 x float> @clip_fragment() {
  ret <4 x float> <float 1.0, float 0.0, float 0.0, float 1.0>
}

; The same packed bytes are fetched into float and integer attributes.
define <4 x float> @packed_vertex(<2 x float> %xy, <2 x i16> %zw) {
  %f = uitofp <2 x i16> %zw to <2 x float>
  %p = shufflevector <2 x float> %xy, <2 x float> %f, <4 x i32> <i32 0, i32 1, i32 2, i32 3>
  ret <4 x float> %p
}

; [[front_facing]] is a bool in NIR whatever its AIR type, and so is its truncation.
define <4 x float> @facing_fragment(i8 zeroext %front) {
  %b = trunc i8 %front to i1
  %f = select i1 %b, float 1.0, float 0.5
  %c = insertelement <4 x float> zeroinitializer, float %f, i32 0
  ret <4 x float> %c
}

; Only a single-sampled pass keeps the facing test.
declare i32 @air.get_num_samples.i32()
define <4 x float> @samples_fragment(i8 zeroext %front) {
  %n = call i32 @air.get_num_samples.i32()
  %four = icmp eq i32 %n, 4
  %b = trunc i8 %front to i1
  %f = select i1 %b, float 1.0, float 0.5
  %g = select i1 %four, float 0.25, float %f
  %c = insertelement <4 x float> zeroinitializer, float %g, i32 0
  ret <4 x float> %c
}

define <{ <4 x half>, float }> @depth_fragment() {
  ret <{ <4 x half>, float }> <{ <4 x half> zeroinitializer, float 0.25 }>
}

; Each attribute has its own buffer, as OpenGL on Metal binds them, and a texture buffer holds more.
declare { <4 x float>, i8 } @air.read_texture_buffer_1d.v4f32(ptr addrspace(1), i32, i32)
define <4 x float> @buffers_vertex(<4 x float> %a0, <4 x float> %a1, <4 x float> %a2, <4 x float> %a3, <4 x float> %a4, <4 x float> %a5, <4 x float> %a6, <4 x float> %a7, <4 x float> %a8, <4 x float> %a9, <4 x float> %a10, <4 x float> %a11, <4 x float> %a12, <4 x float> %a13, <4 x float> %a14, <4 x float> %a15, ptr addrspace(1) %t) {
  %r = call { <4 x float>, i8 } @air.read_texture_buffer_1d.v4f32(ptr addrspace(1) %t, i32 5000, i32 0)
  %s0 = extractvalue { <4 x float>, i8 } %r, 0
  %s1 = fadd <4 x float> %s0, %a0
  %s2 = fadd <4 x float> %s1, %a1
  %s3 = fadd <4 x float> %s2, %a2
  %s4 = fadd <4 x float> %s3, %a3
  %s5 = fadd <4 x float> %s4, %a4
  %s6 = fadd <4 x float> %s5, %a5
  %s7 = fadd <4 x float> %s6, %a6
  %s8 = fadd <4 x float> %s7, %a7
  %s9 = fadd <4 x float> %s8, %a8
  %s10 = fadd <4 x float> %s9, %a9
  %s11 = fadd <4 x float> %s10, %a10
  %s12 = fadd <4 x float> %s11, %a11
  %s13 = fadd <4 x float> %s12, %a12
  %s14 = fadd <4 x float> %s13, %a13
  %s15 = fadd <4 x float> %s14, %a14
  %s16 = fadd <4 x float> %s15, %a15
  ret <4 x float> %s16
}

; A cube map with a level: V3D's texture unit reads it, not memory.
declare { <4 x float>, i8 } @air.sample_texture_cube.v4f32(ptr addrspace(1), ptr addrspace(2), <3 x float>, i1, float, float, i32)
define <4 x float> @cube_fragment(ptr addrspace(1) %t, ptr addrspace(2) %s) {
  %r = call { <4 x float>, i8 } @air.sample_texture_cube.v4f32(ptr addrspace(1) %t, ptr addrspace(2) %s, <3 x float> <float 0.5, float -2.0, float 1.0>, i1 true, float 1.0, float 0.0, i32 0)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  ret <4 x float> %c
}

; Comparisons of one value in a row, which LLVM turns into a switch.
define <4 x float> @choice_fragment(ptr addrspace(2) %u) {
  %x = load i32, ptr addrspace(2) %u, align 4
  %a = getelementptr inbounds i8, ptr addrspace(2) %u, i64 16
  %is0 = icmp eq i32 %x, 0
  br i1 %is0, label %zero, label %not0
zero:
  %v0 = load <4 x float>, ptr addrspace(2) %a, align 16
  br label %end
not0:
  %is1 = icmp eq i32 %x, 1
  br i1 %is1, label %one, label %not1
one:
  %b = getelementptr inbounds i8, ptr addrspace(2) %u, i64 32
  %v1 = load <4 x float>, ptr addrspace(2) %b, align 16
  br label %end
not1:
  %is2 = icmp eq i32 %x, 2
  br i1 %is2, label %two, label %end
two:
  %c = getelementptr inbounds i8, ptr addrspace(2) %u, i64 48
  %v2 = load <4 x float>, ptr addrspace(2) %c, align 16
  br label %end
end:
  %r = phi <4 x float> [ %v0, %zero ], [ %v1, %one ], [ %v2, %two ], [ zeroinitializer, %not1 ]
  ret <4 x float> %r
}

!air.vertex = !{!0, !11, !23}
!0 = !{ptr @clip_vertex, !1, !4}
!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4"}
!3 = !{!"air.clip_distance", !"air.clip_distance_array_size", i32 6, !"air.arg_type_name", !"float"}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4"}
!6 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"ushort2"}
; Libraries can list hundreds of functions of one stage. Look past the 64th.
!air.fragment = !{!7, !15, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !7, !19, !22, !42, !46}
!7 = !{ptr @clip_fragment, !8, !10}
!8 = !{!9}
!9 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!10 = !{}
!11 = !{ptr @packed_vertex, !12, !13}
!12 = !{!2}
!13 = !{!14, !6}
!14 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float2"}
!15 = !{ptr @depth_fragment, !16, !10}
!16 = !{!17, !18}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"half4"}
!18 = !{!"air.depth", !"air.depth_qualifier", !"air.any", !"air.arg_type_name", !"float"}
!19 = !{ptr @facing_fragment, !8, !20}
!20 = !{!21}
!21 = !{i32 0, !"air.front_facing", !"air.arg_type_name", !"bool"}
!22 = !{ptr @samples_fragment, !8, !20}
!23 = !{ptr @buffers_vertex, !12, !24}
!24 = !{!25, !26, !27, !28, !29, !30, !31, !32, !33, !34, !35, !36, !37, !38, !39, !40, !41}
!25 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4"}
!26 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float4"}
!27 = !{i32 2, !"air.vertex_input", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"float4"}
!28 = !{i32 3, !"air.vertex_input", !"air.location_index", i32 3, i32 1, !"air.arg_type_name", !"float4"}
!29 = !{i32 4, !"air.vertex_input", !"air.location_index", i32 4, i32 1, !"air.arg_type_name", !"float4"}
!30 = !{i32 5, !"air.vertex_input", !"air.location_index", i32 5, i32 1, !"air.arg_type_name", !"float4"}
!31 = !{i32 6, !"air.vertex_input", !"air.location_index", i32 6, i32 1, !"air.arg_type_name", !"float4"}
!32 = !{i32 7, !"air.vertex_input", !"air.location_index", i32 7, i32 1, !"air.arg_type_name", !"float4"}
!33 = !{i32 8, !"air.vertex_input", !"air.location_index", i32 8, i32 1, !"air.arg_type_name", !"float4"}
!34 = !{i32 9, !"air.vertex_input", !"air.location_index", i32 9, i32 1, !"air.arg_type_name", !"float4"}
!35 = !{i32 10, !"air.vertex_input", !"air.location_index", i32 10, i32 1, !"air.arg_type_name", !"float4"}
!36 = !{i32 11, !"air.vertex_input", !"air.location_index", i32 11, i32 1, !"air.arg_type_name", !"float4"}
!37 = !{i32 12, !"air.vertex_input", !"air.location_index", i32 12, i32 1, !"air.arg_type_name", !"float4"}
!38 = !{i32 13, !"air.vertex_input", !"air.location_index", i32 13, i32 1, !"air.arg_type_name", !"float4"}
!39 = !{i32 14, !"air.vertex_input", !"air.location_index", i32 14, i32 1, !"air.arg_type_name", !"float4"}
!40 = !{i32 15, !"air.vertex_input", !"air.location_index", i32 15, i32 1, !"air.arg_type_name", !"float4"}
!41 = !{i32 16, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture_buffer<float, read>"}
!42 = !{ptr @cube_fragment, !8, !43}
!43 = !{!44, !45}
!44 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texturecube<float, sample>"}
!45 = !{i32 1, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler"}
!46 = !{ptr @choice_fragment, !8, !47}
!47 = !{!48}
!48 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 64, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 64, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Values"}
