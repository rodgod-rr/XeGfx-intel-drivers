//! macOS 27's RenderBox calls a visible function, `custom_blend`, only when bit 30 of the second word of a uint4 function constant is set,
//! and links no function when it is not (issue 71). The call is then on a dead branch and must not refuse the shader.
use metal2vulkan::passes::{Stage, TransformOptions};

const DIRECT: &str = r#"target triple = "air64_v27-apple-macosx15.7.0"

@_ZN2RB6Shader8Constant13_shader_stateE.MTL_FC_INIT_0_Dv4_j = internal local_unnamed_addr addrspace(2) externally_initialized constant <4 x i32> undef, section "air.fc_initializer", align 16
@_ZL13_shader_state = internal unnamed_addr addrspace(2) global <4 x i32> zeroinitializer, align 16

declare <4 x half> @custom_blend.MTL_UNRESOLVED_VISIBLE_FN(<2 x float>, <4 x half>) local_unnamed_addr section "air.externally_defined"

define internal void @_GLOBAL__sub_I_rb() section "air.static_init" {
  %1 = load <4 x i32>, ptr addrspace(2) @_ZN2RB6Shader8Constant13_shader_stateE.MTL_FC_INIT_0_Dv4_j, align 16
  store <4 x i32> %1, ptr addrspace(2) @_ZL13_shader_state, align 16
  ret void
}

define void @k(ptr addrspace(1) %out) {
entry:
  %s = load <4 x i32>, ptr addrspace(2) @_ZL13_shader_state, align 16
  %w = extractelement <4 x i32> %s, i64 1
  %flag = and i32 %w, 1073741824
  %none = icmp eq i32 %flag, 0
  br i1 %none, label %internal, label %custom

custom:
  %r = call <4 x half> @custom_blend.MTL_UNRESOLVED_VISIBLE_FN(<2 x float> zeroinitializer, <4 x half> zeroinitializer)
  br label %done

internal:
  br label %done

done:
  %c = phi <4 x half> [ %r, %custom ], [ <half 0xH3C00, half 0xH3C00, half 0xH3C00, half 0xH3C00>, %internal ]
  %x = extractelement <4 x half> %c, i64 0
  %f = fpext half %x to float
  store float %f, ptr addrspace(1) %out, align 4
  ret void
}

!air.kernel = !{!0}
!air.function_constants = !{!5}
!0 = !{ptr @k, !1, !2}
!1 = !{}
!2 = !{!3}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!5 = !{ptr addrspace(2) @_ZN2RB6Shader8Constant13_shader_stateE.MTL_FC_INIT_0_Dv4_j, !"uint4", !"_shader_state", i32 0, i1 true}
"#;

/// The word read straight from the vector's memory, as an optimised shader may have it
fn one_word(address: &str) -> String {
    DIRECT.replace("  %w = extractelement <4 x i32> %s, i64 1\n", &format!("  %w = load i32, ptr addrspace(2) {address}, align 4\n"))
        .replace("  %s = load <4 x i32>, ptr addrspace(2) @_ZL13_shader_state, align 16\n  %w = load", "  %w = load")
}

fn shapes() -> [String; 3] {
    [
        DIRECT.to_string(),
        one_word("getelementptr inbounds (<4 x i32>, ptr addrspace(2) @_ZL13_shader_state, i64 0, i64 1)"),
        one_word("getelementptr inbounds (i8, ptr addrspace(2) @_ZL13_shader_state, i64 4)"),
    ]
}

fn translate(ll: &str, word1: u32) -> Result<usize, String> {
    let value: Vec<u8> = [3u32, word1, 0, 0].iter().flat_map(|w| w.to_le_bytes()).collect();
    let sp = metal2vulkan::specialize_air_function_constants(ll, &[(0, value)])?;
    metal2vulkan::translate_native_no_retry_constructed_with_options(sp.as_ref(), Stage::Kernel, TransformOptions::default()).map(|spv| spv.len())
}

#[test]
fn the_call_is_dead_when_the_constant_does_not_ask_for_it() {
    for ll in shapes() {
        for w in [0u32, 0x20000, 0x24000, 0x80000, 0x130000, 0x20001] {
            let r = translate(&ll, w);
            assert!(matches!(r, Ok(n) if n > 0), "word 1 = {w:#x}: {r:?}");
        }
    }
}

#[test]
fn the_call_is_refused_when_the_constant_asks_for_it() {
    for ll in shapes() {
        let r = translate(&ll, 1 << 30);
        assert!(matches!(&r, Err(e) if e.contains("is called on a live path")), "{r:?}");
    }
}

#[test]
fn another_bit_of_another_word_does_not_decide_it() {
    let value: Vec<u8> = [1u32 << 30, 0, 1 << 30, 1 << 30].iter().flat_map(|w| w.to_le_bytes()).collect();
    for ll in shapes() {
        let sp = metal2vulkan::specialize_air_function_constants(&ll, &[(0, value.clone())]).unwrap();
        assert!(sp.contains("br i1 true, label %internal, label %custom"), "{sp}");
    }
}

#[test]
fn a_shader_without_such_a_call_is_left_alone() {
    let ll = DIRECT.replace("custom_blend.MTL_UNRESOLVED_VISIBLE_FN", "custom_blend");
    let value: Vec<u8> = [0u32; 4].iter().flat_map(|w| w.to_le_bytes()).collect();
    let sp = metal2vulkan::specialize_air_function_constants(&ll, &[(0, value)]).unwrap();
    assert!(sp.contains("br i1 %none, label %internal, label %custom"), "{sp}");
}
