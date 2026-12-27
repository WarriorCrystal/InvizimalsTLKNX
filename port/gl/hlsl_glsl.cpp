// hlsl_glsl.cpp -- the renderer's generated HLSL to GLSL 4.30, through glslang
// (HLSL front end -> SPIR-V) and SPIRV-Cross (SPIR-V -> GLSL).
//
// The text that comes back starts with the register map the GL side needs,
// one "//@" line each, so a cached shader is self-contained:
//   //@T <unit> <t reg> <s reg or -1> <2|C|B>   texture unit
//   //@B <binding> <b reg>                      uniform buffer
//   //@A <location> <semantic> <index>          vertex input
//   //@C <n>                                    clip distances written
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <SPIRV/GlslangToSpv.h>
#include <spirv_glsl.hpp>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include "d3d12_gl_xlat.h"

namespace {

void replace_all(std::string& s, const std::string& a, const std::string& b)
{
    for (size_t p = 0; (p = s.find(a, p)) != std::string::npos; p += b.size()) s.replace(p, a.size(), b);
}

// SPIRV-Cross pairs whole variables, so an indexed sampler or texture array
// loses its index. The decompiler only ever uses constant indices: give every
// element its own variable.
void split_array(std::string& s, const char* type, const char* name, char reg)
{
    const std::string arr = std::string(name) + "[16] : register(" + reg + "0);";
    size_t p = s.find(arr);
    if (p == std::string::npos) return;
    size_t b = s.rfind(type, p);
    if (b == std::string::npos) return;
    std::string decl;
    for (int i = 0; i < 16; i++)
        decl += std::string(type) + " " + name + "_" + std::to_string(i) + " : register(" + reg + std::to_string(i) + ");\n";
    s.replace(b, p + arr.size() - b, decl);
    for (int i = 0; i < 16; i++)
        replace_all(s, std::string(name) + "[" + std::to_string(i) + "]", std::string(name) + "_" + std::to_string(i));
}

// The decompilers keep registers in arrays cleared by a loop. Mesa unrolls
// loops only up to 32 passes, and an array it cannot take apart lives in slow
// memory. Every index is a constant: make each used register a variable.
bool drop(std::string& s, const std::string& a)
{
    size_t p = s.find(a);
    if (p == std::string::npos) return false;
    s.erase(p, a.size());
    return true;
}
void split_registers(std::string& s, const char* name, int n, const char* init)
{
    const std::string decl = std::string("float4 ") + name + "[" + std::to_string(n) + "];";
    const size_t at = s.find(decl);
    if (at == std::string::npos) return;
    const std::string pre = std::string(name) + "[";
    auto is_use = [&](size_t p) { return p == 0 || !(isalnum((unsigned char)s[p - 1]) || s[p - 1] == '_' || s[p - 1] == '.'); };
    std::vector<bool> used((size_t)n, false);
    for (size_t p = at + decl.size(); (p = s.find(pre, p)) != std::string::npos; p += pre.size()) {
        if (!is_use(p)) continue;
        if (!isdigit((unsigned char)s[p + pre.size()])) return;   // indexed: leave the array
        const int k = atoi(s.c_str() + p + pre.size());
        if (k < n) used[(size_t)k] = true;
    }
    std::string out = s.substr(0, at), d;
    for (int i = 0; i < n; i++)
        if (used[(size_t)i]) d += std::string("float4 ") + name + "_" + std::to_string(i) + " = " + init + "; ";
    out += d;
    for (size_t p = at + decl.size(); p < s.size();) {
        if (s.compare(p, pre.size(), pre) == 0 && is_use(p)) {
            size_t e = s.find(']', p);
            out += std::string(name) + "_" + s.substr(p + pre.size(), e - p - pre.size());
            p = e + 1;
        } else out += s[p++];
    }
    s.swap(out);
}
void split_all_registers(std::string& s)
{
    const std::string keep = s;
    if (drop(s, "[unroll] for (int _i = 0; _i < 48; _i++) { r[_i] = (float4)0; h[_i] = (float4)0; }")) {
        split_registers(s, "r", 48, "(float4)0");
        split_registers(s, "h", 48, "(float4)0");
        if (s.find("float4 r[48];") != std::string::npos || s.find("float4 h[48];") != std::string::npos) s = keep;
    } else if (drop(s, "[unroll] for (int _i=0;_i<32;_i++) r[_i]=(float4)0;") &&
               drop(s, "[unroll] for (int _j=0;_j<16;_j++) o[_j]=float4(0,0,0,1);")) {
        drop(s, "[unroll] for (int _k=0;_k<16;_k++) v[_k]=float4(0,0,0,1);");
        split_registers(s, "r", 32, "(float4)0");
        split_registers(s, "o", 16, "float4(0,0,0,1)");
        split_registers(s, "v", 16, "float4(0,0,0,1)");
        if (s.find("float4 r[32];") != std::string::npos || s.find("float4 o[16];") != std::string::npos) s = keep;
    }
}

// A location for every semantic, the same in both stages, so stages compiled
// apart link by location.
int semantic_location(const std::string& sem, std::string* base, int* index)
{
    size_t e = sem.size();
    while (e && isdigit((unsigned char)sem[e - 1])) e--;
    std::string b = sem.substr(0, e);
    for (char& c : b) c = (char)toupper((unsigned char)c);
    int n = e < sem.size() ? atoi(sem.c_str() + e) : 0;
    if (base) *base = b;
    if (index) *index = n;
    if (b == "TEXCOORD") return n;
    if (b == "COLOR") return 10 + n;
    if (b == "ATTR") return n;
    if (b == "POSITION") return 15;
    return 13;
}

}  // namespace

extern "C" char* hlsl_to_glsl(const char* text, size_t len, int ps, char** err)
{
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    static bool once = glslang::InitializeProcess();
    (void)once;
    if (err) *err = nullptr;
    auto fail = [&](const std::string& m) -> char* { if (err) *err = strdup(m.c_str()); return nullptr; };

    std::string src(text, len);
    split_array(src, "SamplerState", "rsx_samp", 's');
    split_array(src, "Texture2D", "rsx_tex", 't');
    split_all_registers(src);

    const EShLanguage stage = ps ? EShLangFragment : EShLangVertex;
    glslang::TShader sh(stage);
    const char* cs = src.c_str();
    sh.setStrings(&cs, 1);
    sh.setEntryPoint("main");
    sh.setSourceEntryPoint("main");
    sh.setEnvInput(glslang::EShSourceHlsl, stage, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    sh.setEnvTargetHlslFunctionality1();
    sh.setAutoMapLocations(true);
    sh.setAutoMapBindings(true);
    const EShMessages msg = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl | EShMsgHlslLegalization);
    if (!sh.parse(GetDefaultResources(), 100, false, msg)) return fail(std::string("parse: ") + sh.getInfoLog());
    glslang::TProgram prog;
    prog.addShader(&sh);
    if (!prog.link(msg) || !prog.mapIO()) return fail(std::string("link: ") + prog.getInfoLog());
    std::vector<unsigned> spv;
    glslang::SpvOptions so;
    so.disableOptimizer = true;
    glslang::GlslangToSpv(*prog.getIntermediate(stage), spv, &so);

    try {
        spirv_cross::CompilerGLSL c(std::move(spv));
        spirv_cross::CompilerGLSL::Options o;
        o.version = 430;
        o.es = false;
        o.vulkan_semantics = false;
        o.enable_420pack_extension = true;
        o.vertex.fixup_clipspace = false;
        o.vertex.flip_vert_y = false;
        c.set_common_options(o);

        const auto live = c.get_active_interface_variables();
        c.set_enabled_interface_variables(live);
        const uint32_t dummy = c.build_dummy_sampler_for_combined_images();
        c.build_combined_image_samplers();
        spirv_cross::ShaderResources res = c.get_shader_resources(live);
        std::string head;
        char line[160];

        int unit = ps ? 0 : 16;   // the stages' units do not overlap
        for (const auto& r : c.get_combined_image_samplers()) {
            const int t = (int)c.get_decoration(r.image_id, spv::DecorationBinding);
            const int s = r.sampler_id == dummy ? -1 : (int)c.get_decoration(r.sampler_id, spv::DecorationBinding);
            const auto& ty = c.get_type_from_variable(r.image_id);
            c.set_name(r.combined_id, "tex" + std::to_string(unit));
            c.set_decoration(r.combined_id, spv::DecorationBinding, (uint32_t)unit);
            snprintf(line, sizeof line, "//@T %d %d %d %c\n", unit++, t, s, ty.image.dim == spv::DimCube ? 'C' : '2');
            head += line;
        }
        for (const auto& r : res.separate_images) {   // Buffer<>: no sampler
            const auto& ty = c.get_type(r.type_id);
            if (ty.image.dim != spv::DimBuffer) continue;
            snprintf(line, sizeof line, "//@T %d %d -1 B\n", unit, (int)c.get_decoration(r.id, spv::DecorationBinding));
            c.set_decoration(r.id, spv::DecorationBinding, (uint32_t)unit++);
            head += line;
        }
        for (const auto& r : res.uniform_buffers) {
            const int b = (int)c.get_decoration(r.id, spv::DecorationBinding);
            const int bind = b + (ps ? 8 : 0);
            c.set_decoration(r.id, spv::DecorationBinding, (uint32_t)bind);
            snprintf(line, sizeof line, "//@B %d %d\n", bind, b);
            head += line;
        }
        auto place = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& v, bool attr) {
            int next = 0;
            for (const auto& r : v) {
                std::string sem = c.has_decoration(r.id, spv::DecorationHlslSemanticGOOGLE)
                    ? c.get_decoration_string(r.id, spv::DecorationHlslSemanticGOOGLE) : std::string("UNKNOWN");
                std::string base; int ix;
                int loc = semantic_location(sem, &base, &ix);
                if (attr) {
                    if (base != "ATTR") loc = next++;   // the built-in shaders: in order
                    snprintf(line, sizeof line, "//@A %d %s %d\n", loc, base.c_str(), ix);
                    head += line;
                } else {
                    // the stages name a varying differently; location decides
                    c.set_name(r.id, "v" + std::to_string(loc));
                }
                c.set_decoration(r.id, spv::DecorationLocation, (uint32_t)loc);
            }
        };
        place(res.stage_inputs, !ps);
        if (!ps) place(res.stage_outputs, false);

        std::string out = c.compile();
        if (!ps) {
            size_t p = out.find("float gl_ClipDistance[");
            if (p != std::string::npos) {
                snprintf(line, sizeof line, "//@C %d\n", atoi(out.c_str() + p + 22));
                head += line;
            }
        }
        return strdup((head + out).c_str());
    } catch (const std::exception& e) {
        return fail(std::string("spirv-cross: ") + e.what());
    }
}
