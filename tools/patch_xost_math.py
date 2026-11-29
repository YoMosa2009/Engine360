#!/usr/bin/env python3
"""Apply the local, reproducible xost RGB/scalar math repair to the installed SDK.

The compiler represented scalar pow as broadcast but wrote only X, and lowered
vector sqrt/exp/log/rsq as one scalar operation reading W. Both are observable
with test_shader_math.py and cause undefined or monochrome scene output.
"""
from pathlib import Path


def patch_post_scheduling(sdk):
    """Ungrouped shaders use strict instruction ordering for dependent reads.

    Hardware captures isolate corruption downstream of the clean scene.
    The dependent scene -> ALU -> LUT fetch chain is a suspect. Keep each instruction serialized, with optimizer/coissue off in
    the build script, instead of relying on an EXEC boundary to retire reads.
    """
    path = Path(sdk) / "src/xsc_program.c"
    text = path.read_text()
    if "FortniteS1 conservative dependent fetches" in text:
        return
    start = text.index("static CfEntry exec_entry(")
    end = text.index("\n// The control flow entries", start)
    block = text[start:end]
    before = "const bool waits = op->is_fetch ?"
    tail = "any_written(written, defs, def_count, XSC_WRITTEN_FETCH);"
    if block.count(before) != 1 or block.count(tail) != 1:
        raise RuntimeError("xost scheduler changed; inspect before applying dependent-fetch repair")
    block = block.replace(before, "// FortniteS1 conservative dependent fetches: ungrouped mode waits at every instruction.\n\t\tconst bool waits = !p->group_fetches || (op->is_fetch ?")
    block = block.replace(tail, "any_written(written, defs, def_count, XSC_WRITTEN_FETCH));")
    path.write_text(text[:start] + block + text[end:])
    print("applied xost conservative instruction ordering for ungrouped shaders")


SCALAR_OP = r'''static int64_t scalar_op(XscLower *l, const XscInstr *ins, int64_t sop, int64_t dst, bool export_)
{
	// FortniteS1 RGB math repair: scalar functions broadcast; vectors are per-component.
	const int64_t size = xsdk_xsc_vec_size(l, arg(ins, 0));
	if (size <= 1) {
		ScalarSource source;
		if (!scalar_source(l, arg(ins, 0), &source))
			return XSC_NONE;
		return scalar_result(l, sop, source.o, source.comp, dst, export_);
	}
	XscOperand input;
	if (!arg_operand(l, ins, 0, &input))
		return XSC_NONE;
	for (int64_t i = 0; i < size; i++) {
		const int64_t value = xsdk_xsc_emit_scalar(l, sop, xsdk_xsc_fresh(l), input, i, 0xF);
		if (value == XSC_NONE || !xsc_emit2(l, XSC_VECTOR_MAX, xsc_temp(value), xsc_temp(value),
			dst, export_, (int64_t)1 << i))
			return XSC_NONE;
	}
	return dst;
}
'''


def patch(sdk):
    patch_post_scheduling(sdk)
    path = Path(sdk) / "src/xsc_lower_glsl.c"
    text = path.read_text()
    if "FortniteS1 RGB math repair" in text:
        return
    start = text.index("static int64_t scalar_op(")
    end = text.index("\nstatic int64_t ", start + 1)
    original = text[start:end]
    if "return scalar_result(l, sop, ox, 3, dst, export_);" not in original:
        raise RuntimeError("xost scalar lowering changed; inspect before applying local repair")
    text = text[:start] + SCALAR_OP + text[end:]
    start = text.index("static int64_t power(")
    end = text.index("\nstatic int64_t ", start + 1)
    original = text[start:end]
    mask = "dst, export_, (int64_t)1 << i)"
    exponent = "xsc_src(oy, false, xsdk_xsc_bsw(0))"
    if original.count(mask) != 1 or original.count(exponent) != 1:
        raise RuntimeError("xost power lowering changed; inspect before applying local repair")
    fixed = original.replace(mask, "dst, export_, n == 1 ? 0xF : (int64_t)1 << i)")
    fixed = fixed.replace(exponent, "xsc_src(oy, false, xsdk_xsc_bsw(n == 1 ? 0 : i))")
    text = text[:start] + fixed + text[end:]
    path.write_text(text)
    print("applied local xost scalar broadcast and per-channel math repair")


if __name__ == "__main__":
    import sys
    patch(Path(sys.argv[1]))
