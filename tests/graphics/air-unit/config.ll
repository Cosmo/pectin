; A fragment function that chooses by a configuration in buffer 0. Byte 0 is the number of records, and the kind
; used is that of the last record, so its address is itself decided by the configuration.
target triple = "air64_v29-apple-macosx27.2.0"

define <4 x float> @config_vertex(i32 %id) {
  %x = uitofp i32 %id to float
  %p = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %x, i32 0
  ret <4 x float> %p
}

define <4 x float> @config_fragment(ptr addrspace(2) %config, ptr addrspace(2) %values) {
entry:
  %count = load i8, ptr addrspace(2) %config, align 1
  %empty = icmp eq i8 %count, 0
  br i1 %empty, label %none, label %some
none:
  ret <4 x float> <float 0.5, float 0.0, float 0.0, float 1.0>
some:
  %last = zext i8 %count to i64
  %at = getelementptr inbounds i8, ptr addrspace(2) %config, i64 %last
  %kind = load i8, ptr addrspace(2) %at, align 1
  switch i8 %kind, label %other [ i8 3, label %buffer
                                  i8 4, label %quarter ]
buffer:
  %value = load <4 x float>, ptr addrspace(2) %values, align 16
  ret <4 x float> %value
quarter:
  ret <4 x float> <float 0.25, float 0.0, float 0.0, float 1.0>
other:
  ret <4 x float> <float 0.75, float 0.0, float 0.0, float 1.0>
}

!air.vertex = !{!0}
!0 = !{ptr @config_vertex, !1, !3}
!1 = !{!2}
!2 = !{!"air.position", !"air.arg_type_name", !"float4"}
!3 = !{!4}
!4 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint"}
!air.fragment = !{!5}
!5 = !{ptr @config_fragment, !6, !8}
!6 = !{!7}
!7 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!8 = !{!9, !10}
!9 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 1, !"air.arg_type_name", !"Config"}
!10 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4"}
