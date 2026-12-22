//! A compute pipeline's `[[stage_in]]` attributes are read from the buffer by the stride, offset and format of its stage-input
//! descriptor. The translator used to read each member as an array of its own type at its natural size, so a float3 attribute
//! in a 12-byte stride came out misaligned from the second element on (189 of 192 components wrong in a copy test), and a
//! struct with several attributes needed one buffer per member instead of the one the application bound.
use metal2vulkan::passes::{
    KernelStageIn, StageInAttribute, StageInFormat, StageInLayout, StageInStep, Stage, TransformOptions,
};
use metal2vulkan::{disassemble, translate_native_no_retry_constructed_with_options};

const KERNEL: &str = include_str!("fixtures/gl/kernel_stage_in_three_attributes.ll");

fn layout(stride: u32, offsets: [u32; 3]) -> KernelStageIn {
    let mut s = KernelStageIn::default();
    s.attributes[0] = Some(StageInAttribute { attribute: 0, buffer_index: 1, offset: offsets[0], format: StageInFormat::Float3 });
    s.attributes[1] = Some(StageInAttribute { attribute: 1, buffer_index: 1, offset: offsets[1], format: StageInFormat::UChar4Normalized });
    s.attributes[2] = Some(StageInAttribute { attribute: 2, buffer_index: 1, offset: offsets[2], format: StageInFormat::Float2 });
    s.layouts[0] = Some(StageInLayout { buffer_index: 1, stride, step: StageInStep::GridX, rate: 1 });
    s
}

fn translate(stage_in: KernelStageIn) -> Result<Vec<u8>, String> {
    translate_native_no_retry_constructed_with_options(
        KERNEL,
        Stage::Kernel,
        TransformOptions { kernel_stage_in: stage_in, ..TransformOptions::default() },
    )
}

fn spirv_val(spv: &[u8]) {
    let out = std::process::Command::new("spirv-val")
        .args(["--target-env", "vulkan1.2", "-"])
        .stdin(std::process::Stdio::piped())
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::piped())
        .spawn()
        .and_then(|mut c| {
            use std::io::Write;
            c.stdin.take().unwrap().write_all(spv)?;
            c.wait_with_output()
        });
    if let Ok(out) = out {
        assert!(out.status.success(), "spirv-val: {}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    }
}

#[test]
fn three_attributes_in_one_24_byte_stride_are_read_from_one_buffer_by_the_descriptor() {
    let spv = translate(layout(24, [0, 12, 16])).unwrap_or_else(|e| panic!("the layout must translate: {e}"));
    let asm = disassemble(&spv).expect("disassemble");
    // the kernel's own output array, and one runtime array of 32-bit words for all three attributes
    assert_eq!(asm.matches("OpTypeRuntimeArray").count(), 2, "{asm}");
    assert!(asm.lines().any(|l| l.trim_end().ends_with("OpConstant  %7  6") || l.contains("OpIMul") && asm.contains("  6\n")), "the element stride is six words:\n{asm}");
    // 3 + 1 + 2 words are loaded, and the packed bytes are unpacked as unorm
    assert!(asm.contains("UnpackUnorm4x8"), "{asm}");
    assert!(asm.matches("OpAccessChain").count() >= 6, "{asm}");
    spirv_val(&spv);
}

#[test]
fn a_12_byte_stride_changes_the_element_step_and_nothing_else() {
    let wide = translate(layout(24, [0, 12, 16])).unwrap();
    let narrow = translate(layout(12, [0, 0, 0])).unwrap_or_else(|e| panic!("{e}"));
    assert_ne!(wide, narrow, "the stride is part of the module");
    let asm = disassemble(&narrow).unwrap();
    assert!(asm.contains("  3\n") && asm.contains("OpIMul"), "a 12-byte stride steps three words per element:\n{asm}");
    spirv_val(&narrow);
}

#[test]
fn a_stride_that_is_not_a_whole_number_of_words_is_refused_not_misread() {
    match translate(layout(22, [0, 12, 16])) {
        Ok(spv) => panic!("a 22-byte stride translated ({} bytes)", spv.len()),
        Err(e) => assert!(e.contains("4-byte aligned"), "{e}"),
    }
}

#[test]
fn without_a_descriptor_the_old_layout_stays() {
    let spv = translate(KernelStageIn::default()).unwrap_or_else(|e| panic!("{e}"));
    let asm = disassemble(&spv).unwrap();
    assert!(asm.matches("OpTypeRuntimeArray").count() >= 4, "one array per member and the output as before:\n{asm}");
}

// The shape of a stage_in copy test over a packed float3 attribute (one attribute, no padding): the case that read 189 of
// 192 components wrong before the descriptor was honoured. The element step must follow the descriptor's stride, not the
// natural size of the attribute's type.
const ONE_FLOAT3: &str = include_str!("fixtures/gl/kernel_stage_in_one_float3.ll");

fn one_float3(stride: u32) -> Result<Vec<u8>, String> {
    let mut s = KernelStageIn::default();
    s.attributes[0] = Some(StageInAttribute { attribute: 0, buffer_index: 1, offset: 0, format: StageInFormat::Float3 });
    s.layouts[0] = Some(StageInLayout { buffer_index: 1, stride, step: StageInStep::GridX, rate: 1 });
    translate_native_no_retry_constructed_with_options(
        ONE_FLOAT3,
        Stage::Kernel,
        TransformOptions { kernel_stage_in: s, ..TransformOptions::default() },
    )
}

#[test]
fn one_float3_in_a_12_byte_stride_is_read_three_words_per_element_from_one_buffer() {
    let spv = one_float3(12).unwrap_or_else(|e| panic!("the layout must translate: {e}"));
    let asm = disassemble(&spv).expect("disassemble");
    // the kernel's output array plus one runtime array of words for the attribute buffer, and no unpack for a float attribute
    assert_eq!(asm.matches("OpTypeRuntimeArray").count(), 2, "{asm}");
    assert!(asm.contains("OpIMul") && asm.contains("  3\n"), "a 12-byte stride steps three words per element:\n{asm}");
    assert!(!asm.contains("UnpackUnorm4x8"), "{asm}");
    spirv_val(&spv);
}

#[test]
fn the_same_float3_in_a_16_byte_stride_steps_four_words_and_is_a_different_module() {
    let packed = one_float3(12).unwrap();
    let padded = one_float3(16).unwrap_or_else(|e| panic!("{e}"));
    assert_ne!(packed, padded, "the stride is part of the module");
    let asm = disassemble(&padded).unwrap();
    assert!(asm.contains("OpIMul") && asm.contains("  4\n"), "a 16-byte stride steps four words per element:\n{asm}");
    spirv_val(&padded);
}

// VFX (the Memoji renderer) blends with a half3 attribute in an 8-byte stride. The format was missing from the table, the
// pipeline failed, and VFX divided by its zero threadgroup size: SecurityAgent and loginwindow crashed at an animated avatar.
#[test]
fn a_half3_in_an_8_byte_stride_reads_two_words_and_keeps_three_lanes() {
    let mut s = KernelStageIn::default();
    s.attributes[0] = Some(StageInAttribute { attribute: 0, buffer_index: 1, offset: 0, format: StageInFormat::Half3 });
    s.layouts[0] = Some(StageInLayout { buffer_index: 1, stride: 8, step: StageInStep::GridX, rate: 1 });
    let spv = translate_native_no_retry_constructed_with_options(
        ONE_FLOAT3,
        Stage::Kernel,
        TransformOptions { kernel_stage_in: s, ..TransformOptions::default() },
    )
    .unwrap_or_else(|e| panic!("the layout must translate: {e}"));
    let asm = disassemble(&spv).expect("disassemble");
    assert_eq!(asm.matches("UnpackHalf2x16").count(), 2, "{asm}");
    spirv_val(&spv);
}

// SceneKit's and VFX's deformers describe indices and weights in 8- and 16-bit formats, which were refused as a whole.
#[test]
fn packed_formats_have_the_size_metal_gives_them() {
    for (metal, bytes) in [(1, 2), (3, 4), (6, 4), (9, 4), (12, 4), (13, 4), (14, 6), (15, 8), (18, 8), (21, 8), (22, 4), (24, 8), (45, 1), (48, 1), (49, 2), (52, 2)] {
        assert_eq!(StageInFormat::packed(metal).unwrap_or_else(|| panic!("format {metal}")).bytes(), bytes, "format {metal}");
    }
    for metal in [0, 25, 40, 41, 44, 53, 54, 55] {
        assert!(StageInFormat::packed(metal).is_none(), "format {metal}");
    }
}

#[test]
fn a_ushort3_normalized_in_a_6_byte_stride_is_cut_out_of_its_words() {
    for (metal, extract) in [(20u32, "OpBitFieldUExtract"), (23, "OpBitFieldSExtract")] {
        let mut s = KernelStageIn::default();
        s.attributes[0] = Some(StageInAttribute { attribute: 0, buffer_index: 1, offset: 0, format: StageInFormat::packed(metal).unwrap() });
        s.layouts[0] = Some(StageInLayout { buffer_index: 1, stride: 6, step: StageInStep::GridX, rate: 1 });
        let spv = translate_native_no_retry_constructed_with_options(
            ONE_FLOAT3,
            Stage::Kernel,
            TransformOptions { kernel_stage_in: s, ..TransformOptions::default() },
        )
        .unwrap_or_else(|e| panic!("format {metal} must translate: {e}"));
        let asm = disassemble(&spv).expect("disassemble");
        assert_eq!(asm.matches(extract).count(), 3, "{asm}");
        spirv_val(&spv);
    }
}

// SceneKit's morph kernels (blend_inc_*_8x_generic) number the normals from attribute 16; with a limit of 16 those
// attributes had no description and were read at the natural size of their type, which lit a changed face wrong.
#[test]
fn an_attribute_numbered_16_or_more_is_read_by_the_descriptor_like_the_first() {
    let at = |n: u32| {
        let ll = ONE_FLOAT3.replace(
            r#"!"air.stage_in", !"air.location_index", i32 0,"#,
            &format!(r#"!"air.stage_in", !"air.location_index", i32 {n},"#),
        );
        assert!(n == 0 || ll != ONE_FLOAT3, "the fixture's attribute number was not found");
        let mut s = KernelStageIn::default();
        s.attributes[n as usize] = Some(StageInAttribute { attribute: n, buffer_index: 1, offset: 0, format: StageInFormat::Float3 });
        s.layouts[0] = Some(StageInLayout { buffer_index: 1, stride: 12, step: StageInStep::GridX, rate: 1 });
        translate_native_no_retry_constructed_with_options(
            &ll,
            Stage::Kernel,
            TransformOptions { kernel_stage_in: s, ..TransformOptions::default() },
        )
        .unwrap_or_else(|e| panic!("attribute {n}: {e}"))
    };
    let first = at(0);
    for n in [16, 30] {
        let spv = at(n);
        assert_eq!(spv, first, "attribute {n} must be read exactly as attribute 0");
        spirv_val(&spv);
    }
}
