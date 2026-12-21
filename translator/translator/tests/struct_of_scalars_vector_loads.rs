//! `load <2 x float>` of a local `{ i32, i32 }`, as Discord 2.0's `path_tile_vertex` reads a point it built from two words.
//! It was refused ("cannot reinterpret load ... with non-bitcastable pointee Struct([Int(32), Int(32)])") and the app, which
//! needs that pipeline, did not open its window.
use metal2vulkan::passes::{Stage, TransformOptions};
use metal2vulkan::{disassemble, translate_native_no_retry_constructed_with_options};

const LOCAL: &str = r#"target triple = "air64_v28-apple-macosx26.7.0"

%struct.Point = type { i32, i32 }

define <{ <4 x float> }> @vs(ptr addrspace(2) readonly %words, i32 %vid) {
entry:
  %p = alloca %struct.Point, align 8
  %n = zext i32 %vid to i64
  %a = getelementptr inbounds i32, ptr addrspace(2) %words, i64 %n
  %x = load i32, ptr addrspace(2) %a, align 4
  %px = getelementptr inbounds %struct.Point, ptr %p, i64 0, i32 0
  store i32 %x, ptr %px, align 8
  %py = getelementptr inbounds %struct.Point, ptr %p, i64 0, i32 1
  store i32 %vid, ptr %py, align 4
  %v = load <2 x float>, ptr %p, align 8
  %wide = shufflevector <2 x float> %v, <2 x float> <float 0.0, float 1.0>, <4 x i32> <i32 0, i32 1, i32 2, i32 3>
  %ret = insertvalue <{ <4 x float> }> undef, <4 x float> %wide, 0
  ret <{ <4 x float> }> %ret
}

!air.vertex = !{!0}
!air.version = !{!7}
!air.language_version = !{!8}

!0 = !{ptr @vs, !1, !3}
!1 = !{!2}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!3 = !{!4, !6}
!4 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"words"}
!6 = !{i32 1, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!7 = !{i32 2, i32 8, i32 0}
!8 = !{!"Metal", i32 2, i32 0, i32 0}
"#;

fn translate(ll: &str) -> Result<Vec<u8>, String> {
    translate_native_no_retry_constructed_with_options(ll, Stage::Vertex, TransformOptions::default())
}

#[test]
fn a_float2_read_of_a_local_struct_of_two_ints_takes_both_members() {
    let spv = translate(LOCAL).unwrap_or_else(|e| panic!("the read must translate: {e}"));
    let asm = disassemble(&spv).expect("disassemble");
    assert_eq!(asm.lines().filter(|l| l.contains("OpBitcast")).count(), 2, "both words become float lanes:\n{asm}");
}

#[test]
fn nested_members_are_read_in_order_and_a_padded_struct_is_still_refused() {
    let nested = LOCAL.replace("%struct.Point = type { i32, i32 }", "%struct.Point = type { i32, i32, { i32, [2 x i32] } }");
    assert_ne!(nested, LOCAL);
    translate(&nested).unwrap_or_else(|e| panic!("only the first two members are read: {e}"));
    // { i32, i64 } has four bytes of padding where the second lane would be: member 1 is not lane 1
    let padded = LOCAL.replace("%struct.Point = type { i32, i32 }", "%struct.Point = type { i32, i64 }").replace("store i32 %vid, ptr %py, align 4", "store i64 %n, ptr %py, align 8");
    assert!(translate(&padded).is_err(), "a lane that falls in padding must not be taken from the next member");
}
