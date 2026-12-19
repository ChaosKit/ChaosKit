#include "GpuSystemCompiler.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "CameraSystem.h"
#include "Lifetime.h"
#include "TransformIndex.h"
#include "TransformParams.h"
#include "TransformSystem.h"
#include "ast/AffineTransform.h"
#include "ast/BinaryFunction.h"
#include "ast/Expression.h"
#include "ast/Formula.h"
#include "ast/Input.h"
#include "ast/MultiStepTransform.h"
#include "ast/Output.h"
#include "ast/Parameter.h"
#include "ast/RandomChoiceTransform.h"
#include "ast/RandomNumber.h"
#include "ast/Transform.h"
#include "ast/UnaryFunction.h"
#include "ast/VariableDeclaration.h"
#include "ast/VariableName.h"
#include "ast/WeightedSumTransform.h"
#include "ast/util.h"
#include "errors.h"

namespace chaoskit::core {

namespace {

// Fixed 64-byte (4 x vec4) std140 header shared by both the particle-init and
// main compute shaders. 64-bit values (seed, tickOffset) are split into Lo/Hi
// uint32 pairs so generated shaders stay portable across Vulkan, Metal, and
// D3D without requiring 64-bit integer shader extensions.
struct UniformHeader {
  uint32_t width;
  uint32_t height;
  int32_t minLifetime;
  int32_t maxLifetime;

  uint32_t particleCount;
  uint32_t ticksPerInvocation;
  uint32_t seededMode;
  uint32_t reserved0;

  uint32_t seedLo;
  uint32_t seedHi;
  uint32_t tickOffsetLo;
  uint32_t tickOffsetHi;

  float halfMax;
  float halfWidth;
  float halfHeight;
  float reserved1;
};

static_assert(sizeof(UniformHeader) == GpuSystemCompiler::kHeaderByteSize);

std::string formatHexUint32(uint32_t value) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%08x", value);
  return std::string(buf);
}

// GLSL has no literal syntax for NaN/Inf, so non-finite AST float literals are
// reconstructed from their exact IEEE-754 bit pattern.
std::string formatNonFiniteGlslFloat(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return "uintBitsToFloat(0x" + formatHexUint32(bits) + "u)";
}

// Formats a finite float32 with full round-trip precision (%.9g), guarantees a
// float token (appending ".0" when needed so GLSL does not parse it as int),
// and parenthesizes negative literals to avoid unary-minus precedence issues.
std::string formatFiniteGlslFloat(float value) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(value));
  std::string out(buf);
  if (out == "-0") {
    out = "-0.0";
  } else if (out.find('.') == std::string::npos &&
             out.find('e') == std::string::npos &&
             out.find('E') == std::string::npos) {
    out += ".0";
  }
  if (!out.empty() && out.front() == '-') {
    out = "(" + out + ")";
  }
  return out;
}

std::string formatGlslFloat(float value) {
  if (!std::isfinite(value)) {
    return formatNonFiniteGlslFloat(value);
  }
  return formatFiniteGlslFloat(value);
}

// Addresses scalar float `floatIndex` inside `vec4 u.packedFloats[]`.
// Packing 4 scalars per vec4 avoids std140's 16-byte array-element stride
// padding, which would otherwise waste 75% of the uniform buffer.
std::string uniformFloatExpr(uint32_t floatIndex) {
  static constexpr char kSwizzle[4] = {'x', 'y', 'z', 'w'};
  return "u.packedFloats[" + std::to_string(floatIndex / 4u) + "]." +
         kSwizzle[floatIndex % 4u];
}

void appendExpressionStructure(const ast::Expression& expr, std::string& out);

void appendTransformStructure(const ast::Transform& transform,
                              std::string& out);

// StructuralExpressionVisitor and StructuralTransformVisitor serialize a
// CameraSystem's AST topology into a canonical string cache key used for:
//   1. GPU compute pipeline caching (reusing a compiled shader whenever only
//      continuous values change, and recompiling on structural AST edits).
//   2. Validating in packUniforms() that a CameraSystem matches a
//   UniformLayout.
//
// Float literals are encoded as raw IEEE-754 hex bits (preserving -0.0/NaN)
// and variable names are length-prefixed so arbitrary characters cannot collide
// with delimiters. TransformParams values, branch weights, and Lifetime bounds
// are intentionally omitted because they live in the UBO rather than the
// shader.
class StructuralExpressionVisitor {
 public:
  explicit StructuralExpressionVisitor(std::string& out) : out_(out) {}

  void operator()(float value) const {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    out_ += "n:" + formatHexUint32(bits);
  }

  void operator()(const ast::Input& input) const {
    out_ += "i:" + std::to_string(static_cast<int>(input.type()));
  }

  void operator()(const ast::Output& output) const {
    out_ += "o:" + std::to_string(static_cast<int>(output.type()));
  }

  void operator()(const ast::Parameter& param) const {
    out_ += "p:" + std::to_string(param.index());
  }

  void operator()(const ast::VariableName& var) const {
    out_ += "v:" + std::to_string(var.name().size()) + ":" + var.name();
  }

  void operator()(const ast::RandomNumber&) const { out_ += 'r'; }

  void operator()(const ast::UnaryFunction& fn) const {
    out_ += "u(" + std::to_string(static_cast<int>(fn.type())) + ",";
    appendExpressionStructure(fn.argument(), out_);
    out_ += ')';
  }

  void operator()(const ast::BinaryFunction& fn) const {
    out_ += "b(" + std::to_string(static_cast<int>(fn.type())) + ",";
    appendExpressionStructure(fn.first(), out_);
    out_ += ',';
    appendExpressionStructure(fn.second(), out_);
    out_ += ')';
  }

 private:
  std::string& out_;
};

void appendExpressionStructure(const ast::Expression& expr, std::string& out) {
  ast::apply_visitor(StructuralExpressionVisitor(out), expr);
}

// Companion to StructuralExpressionVisitor: encodes transform node kinds,
// child arities, formula variable declarations, and coloring expressions for
// the pipeline cache key while omitting continuous weights and parameters.
class StructuralTransformVisitor {
 public:
  explicit StructuralTransformVisitor(std::string& out) : out_(out) {}

  void operator()(const ast::AffineTransform&) const { out_ += 'A'; }

  void operator()(const ast::Formula& formula) const {
    out_ += "F(" + std::to_string(formula.variables().size());
    for (const auto& decl : formula.variables()) {
      out_ +=
          ';' + std::to_string(decl.name().size()) + ':' + decl.name() + '=';
      appendExpressionStructure(decl.definition(), out_);
    }
    out_ += ";x=";
    appendExpressionStructure(formula.x(), out_);
    out_ += ";y=";
    appendExpressionStructure(formula.y(), out_);
    out_ += ')';
  }

  void operator()(const ast::MultiStepTransform& transform) const {
    appendMulti('M', transform.transforms());
  }

  void operator()(const ast::RandomChoiceTransform& transform) const {
    appendMulti('R', transform.transforms());
  }

  void operator()(const ast::WeightedSumTransform& transform) const {
    appendMulti('W', transform.transforms());
  }

 private:
  void appendMulti(char tag,
                   const std::vector<ast::Transform>& children) const {
    out_ += tag;
    out_ += '(' + std::to_string(children.size());
    for (const auto& child : children) {
      out_ += ':';
      appendTransformStructure(child, out_);
    }
    out_ += ')';
  }

  std::string& out_;
};

void appendTransformStructure(const ast::Transform& transform,
                              std::string& out) {
  ast::apply_visitor(StructuralTransformVisitor(out), transform.variant());
  out += ";c(";
  appendExpressionStructure(transform.color(), out);
  out += ')';
}

// Identifies a single AST Parameter(paramIndex) slot so repeated references to
// the same parameter within a formula share one UBO float.
struct ParamKey {
  TransformTarget target;
  size_t paramIndex = 0;

  bool operator==(const ParamKey& other) const {
    return target == other.target && paramIndex == other.paramIndex;
  }
};

struct ParamKeyHash {
  size_t operator()(const ParamKey& key) const noexcept {
    size_t h = key.target.index.hash();
    // Standard boost::hash_combine mix (0x9e3779b9 = floor(2^32 / phi)).
    h ^= std::hash<size_t>{}(key.paramIndex) + 0x9e3779b9U + (h << 6U) +
         (h >> 2U);
    if (key.target.scope == TransformScope::Camera) {
      // Domain-separate Camera scope from System scope (FxHash 64-bit
      // constant).
      h ^= 0x517cc1b727220a95ULL;
    }
    return h;
  }
};

class ShaderBuilder {
 public:
  explicit ShaderBuilder(UniformLayout& layout) : layout_(layout) {}

  uint32_t allocAffine(const TransformTarget& target) {
    const uint32_t offset = layout_.packedFloatCount;
    layout_.affineSlots.push_back({target, offset});
    layout_.packedFloatCount += 6u;
    return offset;
  }

  uint32_t allocParam(const TransformTarget& target, size_t paramIndex) {
    const ParamKey key{target, paramIndex};
    auto it = paramMap_.find(key);
    if (it != paramMap_.end()) {
      return it->second;
    }
    const uint32_t offset = layout_.packedFloatCount;
    layout_.paramSlots.push_back({target, paramIndex, offset});
    paramMap_.emplace(key, offset);
    layout_.packedFloatCount += 1u;
    return offset;
  }

  uint32_t allocRandomChoice(const TransformTarget& target,
                             size_t branchCount) {
    const uint32_t offset = layout_.packedFloatCount;
    if (branchCount > 0) {
      layout_.randomChoiceSlots.push_back({target, branchCount, offset});
      layout_.packedFloatCount += static_cast<uint32_t>(branchCount);
    }
    return offset;
  }

  uint32_t allocWeightedSum(const TransformTarget& target, size_t branchCount) {
    const uint32_t offset = layout_.packedFloatCount;
    if (branchCount > 0) {
      layout_.weightedSumSlots.push_back({target, branchCount, offset});
      layout_.packedFloatCount += static_cast<uint32_t>(branchCount);
    }
    return offset;
  }

  std::string nextTemp(const char* prefix) {
    return std::string(prefix) + "_" + std::to_string(tempCounter_++);
  }

  void emitTransform(std::ostringstream& code, const std::string& indent,
                     const ast::Transform& transform, const std::string& pIn,
                     const std::string& pOut, const TransformTarget& target);

 private:
  struct ExprContext {
    const TransformTarget& target;
    bool allowOutput;
    const std::string& pIn;
    const std::string& pOut;
    const std::string& validVar;
    const std::string& rngVar;
    const std::unordered_map<std::string, std::string>& variables;
  };

  std::string emitExpression(std::ostringstream& code,
                             const std::string& indent,
                             const ast::Expression& expr,
                             const ExprContext& ctx);

  UniformLayout& layout_;
  std::unordered_map<ParamKey, uint32_t, ParamKeyHash> paramMap_;
  uint64_t tempCounter_ = 0;

  class ExprVisitor {
   public:
    ExprVisitor(ShaderBuilder& builder, std::ostringstream& code,
                const std::string& indent, const ExprContext& ctx)
        : builder_(builder), code_(code), indent_(indent), ctx_(ctx) {}

    std::string operator()(float value) const { return formatGlslFloat(value); }

    std::string operator()(const ast::Input& input) const {
      switch (input.type()) {
        case ast::Input::X:
          return ctx_.pIn + ".x";
        case ast::Input::Y:
          return ctx_.pIn + ".y";
        case ast::Input::COLOR:
          return ctx_.pIn + ".z";
      }
      return "0.0";
    }

    std::string operator()(const ast::Output& output) const {
      if (!ctx_.allowOutput) {
        throw OutputNotAvailable();
      }
      switch (output.type()) {
        case ast::Output::X:
          return ctx_.pOut + ".x";
        case ast::Output::Y:
          return ctx_.pOut + ".y";
        case ast::Output::COLOR:
          return ctx_.pOut + ".z";
      }
      return "0.0";
    }

    std::string operator()(const ast::Parameter& param) const {
      const uint32_t slot = builder_.allocParam(ctx_.target, param.index());
      return uniformFloatExpr(slot);
    }

    std::string operator()(const ast::VariableName& var) const {
      auto it = ctx_.variables.find(var.name());
      if (it == ctx_.variables.end()) {
        throw UndefinedVariableError(var.name());
      }
      return it->second;
    }

    std::string operator()(const ast::RandomNumber&) const {
      std::string tmp = builder_.nextTemp("rnd");
      code_ << indent_ << "float " << tmp << " = ck_rand01(" << ctx_.rngVar
            << ");\n";
      return tmp;
    }

    std::string operator()(const ast::UnaryFunction& fn) const {
      const std::string arg =
          builder_.emitExpression(code_, indent_, fn.argument(), ctx_);
      const std::string tmp = builder_.nextTemp("e");
      code_ << indent_ << "float " << tmp << " = ";
      switch (fn.type()) {
        case ast::UnaryFunction::SIN:
          code_ << "sin(" << arg << ")";
          break;
        case ast::UnaryFunction::COS:
          code_ << "cos(" << arg << ")";
          break;
        case ast::UnaryFunction::TAN:
          code_ << "tan(" << arg << ")";
          break;
        case ast::UnaryFunction::MINUS:
          code_ << "-(" << arg << ")";
          break;
        case ast::UnaryFunction::SQRT:
          code_ << "ck_sqrt(" << arg << ", " << ctx_.validVar << ")";
          break;
        case ast::UnaryFunction::ATAN:
          code_ << "atan(" << arg << ")";
          break;
        case ast::UnaryFunction::TRUNC:
          code_ << "trunc(" << arg << ")";
          break;
        case ast::UnaryFunction::EXP:
          code_ << "exp(" << arg << ")";
          break;
        case ast::UnaryFunction::FLOOR:
          code_ << "floor(" << arg << ")";
          break;
        case ast::UnaryFunction::CEIL:
          code_ << "ceil(" << arg << ")";
          break;
        case ast::UnaryFunction::SIGNUM:
          code_ << "ck_signum(" << arg << ")";
          break;
        case ast::UnaryFunction::ABS:
          code_ << "abs(" << arg << ")";
          break;
        case ast::UnaryFunction::NOT:
          code_ << "((" << arg << ") == 0.0 ? 1.0 : 0.0)";
          break;
        case ast::UnaryFunction::FRAC:
          code_ << "ck_frac(" << arg << ", " << ctx_.validVar << ")";
          break;
        case ast::UnaryFunction::SINH:
          code_ << "sinh(" << arg << ")";
          break;
        case ast::UnaryFunction::COSH:
          code_ << "cosh(" << arg << ")";
          break;
      }
      code_ << ";\n";
      return tmp;
    }

    std::string operator()(const ast::BinaryFunction& fn) const {
      const std::string first =
          builder_.emitExpression(code_, indent_, fn.first(), ctx_);
      const std::string second =
          builder_.emitExpression(code_, indent_, fn.second(), ctx_);
      const std::string tmp = builder_.nextTemp("e");
      code_ << indent_ << "float " << tmp << " = ";
      switch (fn.type()) {
        case ast::BinaryFunction::ADD:
          code_ << "(" << first << " + " << second << ")";
          break;
        case ast::BinaryFunction::SUBTRACT:
          code_ << "(" << first << " - " << second << ")";
          break;
        case ast::BinaryFunction::MULTIPLY:
          code_ << "(" << first << " * " << second << ")";
          break;
        case ast::BinaryFunction::DIVIDE:
          code_ << "ck_div(" << first << ", " << second << ", " << ctx_.validVar
                << ")";
          break;
        case ast::BinaryFunction::POWER:
          code_ << "ck_pow(" << first << ", " << second << ", " << ctx_.validVar
                << ")";
          break;
        case ast::BinaryFunction::MODULO:
          code_ << "ck_mod(" << first << ", " << second << ", " << ctx_.validVar
                << ")";
          break;
        case ast::BinaryFunction::AND:
          code_ << "(((" << first << " != 0.0) && (" << second
                << " != 0.0)) ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::OR:
          code_ << "(((" << first << " != 0.0) || (" << second
                << " != 0.0)) ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::LESS_THAN:
          code_ << "((" << first << " < " << second << ") ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::GREATER_THAN:
          code_ << "((" << first << " > " << second << ") ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::EQUALS:
          code_ << "((" << first << " == " << second << ") ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::LESS_THAN_OR_EQUAL:
          code_ << "((" << first << " <= " << second << ") ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::GREATER_THAN_OR_EQUAL:
          code_ << "((" << first << " >= " << second << ") ? 1.0 : 0.0)";
          break;
        case ast::BinaryFunction::DISTANCE:
          code_ << "abs(" << first << " - " << second << ")";
          break;
        case ast::BinaryFunction::ATAN2:
          code_ << "ck_atan2(" << first << ", " << second << ", "
                << ctx_.validVar << ")";
          break;
      }
      code_ << ";\n";
      return tmp;
    }

   private:
    ShaderBuilder& builder_;
    std::ostringstream& code_;
    const std::string& indent_;
    const ExprContext& ctx_;
  };

  class TransformVisitor {
   public:
    TransformVisitor(ShaderBuilder& builder, std::ostringstream& code,
                     const std::string& indent, const std::string& pIn,
                     const std::string& varOut, const TransformTarget& target)
        : builder_(builder),
          code_(code),
          indent_(indent),
          pIn_(pIn),
          varOut_(varOut),
          target_(target) {}

    void operator()(const ast::AffineTransform&) const {
      const uint32_t base = builder_.allocAffine(target_);
      code_ << indent_ << varOut_ << " = vec3(\n"
            << indent_ << "    " << uniformFloatExpr(base + 0u) << " * " << pIn_
            << ".x + " << uniformFloatExpr(base + 1u) << " * " << pIn_
            << ".y + " << uniformFloatExpr(base + 2u) << ",\n"
            << indent_ << "    " << uniformFloatExpr(base + 3u) << " * " << pIn_
            << ".x + " << uniformFloatExpr(base + 4u) << " * " << pIn_
            << ".y + " << uniformFloatExpr(base + 5u) << ",\n"
            << indent_ << "    " << pIn_ << ".z);\n";
    }

    void operator()(const ast::Formula& formula) const {
      std::unordered_map<std::string, std::string> variables;
      const std::string emptyOut;
      const std::string validVar =
          target_.scope == TransformScope::Camera ? "camValid" : "sysValid";
      const std::string rngVar = "rng";
      ExprContext ctx = {target_,  false,  pIn_,     emptyOut,
                         validVar, rngVar, variables};

      for (const auto& decl : formula.variables()) {
        const std::string defExpr =
            builder_.emitExpression(code_, indent_, decl.definition(), ctx);
        const std::string varIdent = builder_.nextTemp("fvar");
        code_ << indent_ << "float " << varIdent << " = " << defExpr << ";\n";
        variables.emplace(decl.name(), varIdent);
      }

      const std::string fx =
          builder_.emitExpression(code_, indent_, formula.x(), ctx);
      const std::string fy =
          builder_.emitExpression(code_, indent_, formula.y(), ctx);
      code_ << indent_ << varOut_ << " = vec3(" << fx << ", " << fy << ", "
            << pIn_ << ".z);\n";
    }

    void operator()(const ast::MultiStepTransform& transform) const {
      const auto& children = transform.transforms();
      if (children.empty()) {
        code_ << indent_ << varOut_ << " = " << pIn_ << ";\n";
        return;
      }

      std::string cur = builder_.nextTemp("msCur");
      code_ << indent_ << "vec3 " << cur << " = " << pIn_ << ";\n";
      TransformIndex childIndex = target_.index.firstChild();
      for (const auto& step : children) {
        const std::string stepOut = builder_.nextTemp("msOut");
        code_ << indent_ << "vec3 " << stepOut << ";\n";
        builder_.emitTransform(code_, indent_, step, cur, stepOut,
                               TransformTarget{target_.scope, childIndex});
        cur = stepOut;
        childIndex = childIndex.nextSibling();
      }
      code_ << indent_ << varOut_ << " = " << cur << ";\n";
    }

    void operator()(const ast::RandomChoiceTransform& transform) const {
      const size_t count = transform.size();
      if (count == 0) {
        code_ << indent_ << varOut_ << " = " << pIn_ << ";\n";
        return;
      }

      const uint32_t base = builder_.allocRandomChoice(target_, count);
      code_ << indent_ << varOut_ << " = " << pIn_ << ";\n";
      code_ << indent_ << "if (";
      for (size_t i = 0; i < count; ++i) {
        if (i > 0) {
          code_ << " || ";
        }
        code_ << "(" << uniformFloatExpr(base + static_cast<uint32_t>(i))
              << " >= 0.0)";
      }
      code_ << ") {\n";

      const std::string innerIndent = indent_ + "    ";
      const std::string branchIndent = innerIndent + "    ";
      const std::string rollVar = builder_.nextTemp("rcRoll");
      code_ << innerIndent << "float " << rollVar << " = ck_rand01(rng);\n";

      const bool trackBranch = target_.scope == TransformScope::System &&
                               target_.index == TransformIndex();
      TransformIndex childIndex = target_.index.firstChild();
      for (size_t i = 0; i < count; ++i) {
        code_ << innerIndent << (i == 0 ? "if (" : "else if (") << rollVar
              << " <= " << uniformFloatExpr(base + static_cast<uint32_t>(i))
              << ") {\n";
        if (trackBranch) {
          code_ << branchIndent << "ck_chosenBranch = " << i << "u;\n";
        }
        builder_.emitTransform(code_, branchIndent, transform.transforms()[i],
                               pIn_, varOut_,
                               TransformTarget{target_.scope, childIndex});
        code_ << innerIndent << "}\n";
        childIndex = childIndex.nextSibling();
      }
      code_ << indent_ << "}\n";
    }

    void operator()(const ast::WeightedSumTransform& transform) const {
      const size_t count = transform.size();
      if (count == 0) {
        code_ << indent_ << varOut_ << " = " << pIn_ << ";\n";
        return;
      }

      const uint32_t base = builder_.allocWeightedSum(target_, count);
      code_ << indent_ << varOut_ << " = vec3(0.0, 0.0, 0.0);\n";
      const std::string branchIndent = indent_ + "    ";
      TransformIndex childIndex = target_.index.firstChild();
      for (size_t i = 0; i < count; ++i) {
        const std::string branchOut = builder_.nextTemp("wsOut");
        code_ << indent_ << "{\n";
        code_ << branchIndent << "vec3 " << branchOut << ";\n";
        builder_.emitTransform(code_, branchIndent, transform.transforms()[i],
                               pIn_, branchOut,
                               TransformTarget{target_.scope, childIndex});
        code_ << branchIndent << varOut_ << " += " << branchOut << " * "
              << uniformFloatExpr(base + static_cast<uint32_t>(i)) << ";\n";
        code_ << indent_ << "}\n";
        childIndex = childIndex.nextSibling();
      }
    }

   private:
    ShaderBuilder& builder_;
    std::ostringstream& code_;
    const std::string& indent_;
    const std::string& pIn_;
    const std::string& varOut_;
    const TransformTarget& target_;
  };
};

std::string ShaderBuilder::emitExpression(std::ostringstream& code,
                                          const std::string& indent,
                                          const ast::Expression& expr,
                                          const ExprContext& ctx) {
  return ast::apply_visitor(ExprVisitor(*this, code, indent, ctx), expr);
}

void ShaderBuilder::emitTransform(std::ostringstream& code,
                                  const std::string& indent,
                                  const ast::Transform& transform,
                                  const std::string& pIn,
                                  const std::string& pOut,
                                  const TransformTarget& target) {
  const std::string varOut = nextTemp("vout");
  code << indent << "vec3 " << varOut << ";\n";
  ast::apply_visitor(TransformVisitor(*this, code, indent, pIn, varOut, target),
                     transform.variant());

  const auto* outColor = transform.color().match(
      [](const ast::Output& o) -> const ast::Output* { return &o; },
      [](const auto&) -> const ast::Output* { return nullptr; });
  if (outColor != nullptr && outColor->type() == ast::Output::COLOR) {
    code << indent << pOut << " = " << varOut << ";\n";
    return;
  }

  const std::unordered_map<std::string, std::string> emptyVars;
  const std::string validVar =
      target.scope == TransformScope::Camera ? "camValid" : "sysValid";
  const std::string rngVar = "rng";
  ExprContext colorCtx = {target,   true,   pIn,      varOut,
                          validVar, rngVar, emptyVars};
  const std::string colorExpr =
      emitExpression(code, indent, transform.color(), colorCtx);
  code << indent << pOut << " = vec3(" << varOut << ".x, " << varOut << ".y, "
       << colorExpr << ");\n";
}

// Walks the AST in the exact same pre-order as ShaderBuilder to populate
// RandomChoiceTransform cumulative thresholds and WeightedSumTransform weights
// into their UniformLayout slots without recompiling the shader.
class WeightCollector {
 public:
  WeightCollector(TransformScope scope, const UniformLayout& layout,
                  size_t& rcCursor, size_t& wsCursor,
                  std::vector<float>& packed)
      : scope_(scope),
        layout_(layout),
        rcCursor_(rcCursor),
        wsCursor_(wsCursor),
        packed_(packed) {}

  void collectTransform(const ast::Transform& transform,
                        const TransformIndex& index) {
    transform.variant().match(
        [](const ast::AffineTransform&) {}, [](const ast::Formula&) {},
        [&](const ast::MultiStepTransform& ms) {
          TransformIndex child = index.firstChild();
          for (const auto& step : ms.transforms()) {
            collectTransform(step, child);
            child = child.nextSibling();
          }
        },
        [&](const ast::RandomChoiceTransform& rc) {
          const size_t count = rc.size();
          if (count > 0) {
            if (rcCursor_ >= layout_.randomChoiceSlots.size()) {
              throw std::invalid_argument(
                  "UniformLayout RandomChoiceSlot count mismatch");
            }
            const auto& slot = layout_.randomChoiceSlots[rcCursor_++];
            const TransformTarget expected{scope_, index};
            if (slot.target != expected || slot.branchCount != count) {
              throw std::invalid_argument(
                  "UniformLayout RandomChoiceSlot mismatch");
            }
            packRandomChoiceWeights(rc.weights(), count, slot.floatOffset);
          }
          TransformIndex child = index.firstChild();
          for (const auto& branch : rc.transforms()) {
            collectTransform(branch, child);
            child = child.nextSibling();
          }
        },
        [&](const ast::WeightedSumTransform& ws) {
          const size_t count = ws.size();
          if (count > 0) {
            if (wsCursor_ >= layout_.weightedSumSlots.size()) {
              throw std::invalid_argument(
                  "UniformLayout WeightedSumSlot count mismatch");
            }
            const auto& slot = layout_.weightedSumSlots[wsCursor_++];
            const TransformTarget expected{scope_, index};
            if (slot.target != expected || slot.branchCount != count) {
              throw std::invalid_argument(
                  "UniformLayout WeightedSumSlot mismatch");
            }
            const auto& weights = ws.weights();
            for (size_t i = 0; i < count; ++i) {
              packed_[slot.floatOffset + i] = static_cast<float>(weights[i]);
            }
          }
          TransformIndex child = index.firstChild();
          for (const auto& branch : ws.transforms()) {
            collectTransform(branch, child);
            child = child.nextSibling();
          }
        });
  }

 private:
  // Packs normalized cumulative probabilities for GPU `roll <= threshold`
  // selection, mirroring TransformInterpreter's CPU semantics:
  //   - Non-positive branches receive -1.0f (never matched by roll in [0, 1)).
  //   - The last positive branch (`lastPositive`) receives 2.0f (> 1.0f) so
  //     float32 rounding never misses it or falls into a trailing zero branch.
  //   - All-non-positive weights fill every slot with -1.0f (shader no-op).
  void packRandomChoiceWeights(const std::vector<double>& weights, size_t count,
                               uint32_t floatOffset) {
    double total = 0.0;
    size_t lastPositive = count;
    for (size_t i = 0; i < count; ++i) {
      const double w = (std::max)(0.0, weights[i]);
      if (w > 0.0) {
        total += w;
        lastPositive = i;
      }
    }

    if (total <= 0.0 || lastPositive == count || !std::isfinite(total)) {
      for (size_t i = 0; i < count; ++i) {
        packed_[floatOffset + i] = -1.0f;
      }
      return;
    }

    double running = 0.0;
    for (size_t i = 0; i < count; ++i) {
      const double w = (std::max)(0.0, weights[i]);
      if (w <= 0.0) {
        packed_[floatOffset + i] = -1.0f;
      } else if (i == lastPositive) {
        packed_[floatOffset + i] = 2.0f;
      } else {
        running += w;
        packed_[floatOffset + i] = static_cast<float>(running / total);
      }
    }
  }

  TransformScope scope_;
  const UniformLayout& layout_;
  size_t& rcCursor_;
  size_t& wsCursor_;
  std::vector<float>& packed_;
};

constexpr char kParticleAndInitHeader[] = R"GLSL(#version 450

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

struct GpuParticle {
    vec4 posColor;
    ivec4 lifeWarmupRng;
};

)GLSL";

constexpr char kUniformHeaderFields[] = R"GLSL(    uint width;
    uint height;
    int minLifetime;
    int maxLifetime;
    uint particleCount;
    uint ticksPerInvocation;
    uint seededMode;
    uint reserved0;
    uint seedLo;
    uint seedHi;
    uint tickOffsetLo;
    uint tickOffsetHi;
    float halfMax;
    float halfWidth;
    float halfHeight;
    float reserved1;
)GLSL";

constexpr char kParticleBufferAndPhilox[] = R"GLSL(
layout(std430, binding = 1) buffer ParticleBuffer {
    GpuParticle particles[];
} particlePool;

// Emulates 32x32 -> 64-bit unsigned multiply via 16-bit half-products for
// portability across Vulkan, Metal, and D3D via SPIRV-Cross.
void ck_umul32(uint a, uint b, out uint hi, out uint lo) {
    uint a0 = a & 0xffffu;
    uint a1 = a >> 16u;
    uint b0 = b & 0xffffu;
    uint b1 = b >> 16u;
    uint p00 = a0 * b0;
    uint p01 = a0 * b1;
    uint p10 = a1 * b0;
    uint p11 = a1 * b1;
    uint mid = (p00 >> 16u) + (p01 & 0xffffu) + (p10 & 0xffffu);
    lo = (p00 & 0xffffu) | ((mid & 0xffffu) << 16u);
    hi = p11 + (p01 >> 16u) + (p10 >> 16u) + (mid >> 16u);
}

// Philox-4x32-10 counter-based parallel PRNG (Salmon et al., SC '11).
// Multipliers 0xd2511f53 / 0xcd9e8d57 and Weyl key increments
// 0x9e3779b9 (floor(2^32 * (phi - 1))) / 0xbb67ae85 (floor(2^32 * (sqrt(3) - 1)))
// are the official Philox-4x32 constants.
uvec4 ck_philox4x32(uvec4 ctr, uvec2 key) {
    for (int r = 0; r < 10; ++r) {
        uint hi0;
        uint lo0;
        uint hi1;
        uint lo1;
        ck_umul32(0xd2511f53u, ctr.x, hi0, lo0);
        ck_umul32(0xcd9e8d57u, ctr.z, hi1, lo1);
        ctr = uvec4(hi1 ^ ctr.y ^ key.x, lo1, hi0 ^ ctr.w ^ key.y, lo0);
        key.x += 0x9e3779b9u;
        key.y += 0xbb67ae85u;
    }
    return ctr;
}
)GLSL";

constexpr char kInitComputeMain[] = R"GLSL(
void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= u.particleCount) {
        return;
    }

    // Reserved counter (gid, 0xffffffff, 0xffffffff, 0) separates particle
    // initialization draws from per-tick simulation counters.
    uvec4 r = ck_philox4x32(
        uvec4(gid, 0xffffffffu, 0xffffffffu, 0u),
        uvec2(u.seedLo, u.seedHi));

    // Scale top 24 bits by 2^-24 (5.9604644775390625e-8) into uniform [0, 1).
    float x = (float(r.x >> 8u) * 5.9604644775390625e-8) * 2.0 - 1.0;
    float y = (float(r.y >> 8u) * 5.9604644775390625e-8) * 2.0 - 1.0;
    float color = float(r.z >> 8u) * 5.9604644775390625e-8;

    int lifetime = -1;
    if (u.maxLifetime >= 0) {
        int minInit = min(u.minLifetime + 1, u.maxLifetime);
        int span = max(1, u.maxLifetime - minInit + 1);
        float u01 = float(r.w >> 8u) * 5.9604644775390625e-8;
        lifetime = minInit + clamp(int(floor(u01 * float(span))), 0, span - 1);
    }

    particlePool.particles[gid].posColor = vec4(x, y, color, 0.0);
    particlePool.particles[gid].lifeWarmupRng =
        ivec4(lifetime, u.minLifetime, 0, 0);
}
)GLSL";

void appendComputeHeader(std::ostringstream& out, const char* uniformBlockName,
                         const std::string& extraUniformFields) {
  out << kParticleAndInitHeader;
  out << "layout(std140, binding = 0) uniform " << uniformBlockName << " {\n"
      << kUniformHeaderFields << extraUniformFields << "} u;\n";
  out << kParticleBufferAndPhilox;
}

constexpr char kShaderHelpers[] = R"GLSL(
layout(std430, binding = 2) buffer HistogramBuffer {
    uint words[];
} histogram;

layout(std430, binding = 3) buffer CounterBuffer {
    uint plottedLo;
    uint plottedHi;
    uint pad0;
    uint pad1;
} counter;

layout(binding = 4) uniform sampler2D colorMapLut;

layout(std430, binding = 5) buffer BlendHitsBuffer {
    uint counts[];
} blendHits;

shared uint s_plotted[64];

// Bit-mask IEEE-754 exponent (0x7f800000 = all 1s -> Inf/NaN) rather than
// relying on GLSL isnan()/isinf(), which fast-math drivers may optimize away.
bool ck_isfinite(float x) {
    return (floatBitsToUint(x) & 0x7f800000u) != 0x7f800000u;
}

// IEEE-754 sign bit (0x80000000), matching CPU std::signbit (-0.0 -> -1.0).
float ck_signum(float x) {
    return ((floatBitsToUint(x) & 0x80000000u) != 0u) ? -1.0 : 1.0;
}

// Safe math wrappers: GPUs leave ops like sqrt(negative), pow(negative, n),
// div-by-zero, or atan(0, 0) undefined instead of guaranteeing IEEE NaN.
// Any invalid domain flips `valid = false` so the tick expires cleanly.
float ck_sqrt(float x, inout bool valid) {
    if (x < 0.0 || !ck_isfinite(x)) {
        valid = false;
        return 0.0;
    }
    return sqrt(x);
}

float ck_div(float a, float b, inout bool valid) {
    if (b == 0.0 || !ck_isfinite(a) || !ck_isfinite(b)) {
        valid = false;
        return 0.0;
    }
    float res = a / b;
    if (!ck_isfinite(res)) {
        valid = false;
        return 0.0;
    }
    return res;
}

float ck_frac(float x, inout bool valid) {
    if (!ck_isfinite(x)) {
        valid = false;
        return 0.0;
    }
    return x - trunc(x);
}

float ck_mod(float a, float b, inout bool valid) {
    if (!ck_isfinite(a) || !ck_isfinite(b) || b == 0.0) {
        valid = false;
        return 0.0;
    }
    return a - b * trunc(a / b);
}

float ck_atan2(float y, float x, inout bool valid) {
    if (!ck_isfinite(y) || !ck_isfinite(x)) {
        valid = false;
        return 0.0;
    }
    if (y == 0.0 && x == 0.0) {
        return 0.0;
    }
    return atan(y, x);
}

float ck_pow(float base, float exponent, inout bool valid) {
    if (!ck_isfinite(base) || !ck_isfinite(exponent)) {
        valid = false;
        return 0.0;
    }
    if (exponent == 0.0) {
        return 1.0;
    }
    if (base == 0.0) {
        if (exponent < 0.0) {
            valid = false;
            return 0.0;
        }
        return 0.0;
    }
    if (base < 0.0) {
        if (trunc(exponent) != exponent) {
            valid = false;
            return 0.0;
        }
        float mag = pow(-base, exponent);
        if (!ck_isfinite(mag)) {
            valid = false;
            return 0.0;
        }
        bool odd = abs(exponent - 2.0 * trunc(exponent * 0.5)) > 0.5;
        return odd ? -mag : mag;
    }
    float res = pow(base, exponent);
    if (!ck_isfinite(res)) {
        valid = false;
        return 0.0;
    }
    return res;
}

struct CkRng {
    uvec4 ctr;
    uvec2 key;
    uvec4 pool;
    uint cursor;
    uint tickLo;
    uint tickHi;
    uint drawSubIndex;
};

uint ck_lane(uvec4 v, uint lane) {
    if (lane == 0u) return v.x;
    if (lane == 1u) return v.y;
    if (lane == 2u) return v.z;
    return v.w;
}

// Two RNG modes:
//   - Seeded: stateless Philox(gid, tickLo, tickHi, drawBlock), making output
//     invariant to how ticks are batched across dispatches.
//   - Unseeded: persistent 64-bit per-particle counter saved across frames.
uint ck_next_u32(inout CkRng rng) {
    if (u.seededMode != 0u) {
        uint block = rng.drawSubIndex >> 2u;
        uint lane = rng.drawSubIndex & 3u;
        if (rng.cursor != block) {
            rng.pool = ck_philox4x32(
                uvec4(gl_GlobalInvocationID.x, rng.tickLo, rng.tickHi, block),
                rng.key);
            rng.cursor = block;
        }
        rng.drawSubIndex += 1u;
        return ck_lane(rng.pool, lane);
    }
    if (rng.cursor >= 4u) {
        rng.ctr.x += 1u;
        if (rng.ctr.x == 0u) {
            rng.ctr.y += 1u;
        }
        rng.pool = ck_philox4x32(rng.ctr, rng.key);
        rng.cursor = 0u;
    }
    uint word = ck_lane(rng.pool, rng.cursor);
    rng.cursor += 1u;
    return word;
}

// Uniform float in [0, 1) using top 24 bits * 2^-24 (float32 mantissa width).
float ck_rand01(inout CkRng rng) {
    return float(ck_next_u32(rng) >> 8u) * 5.9604644775390625e-8;
}

// Emulates 64-bit unsigned atomic add via two 32-bit words (low + carry).
void ck_atomicAdd64(uint wordIdx, uint val) {
    if (val == 0u) {
        return;
    }
    uint old = atomicAdd(histogram.words[wordIdx], val);
    if (old + val < old) {
        atomicAdd(histogram.words[wordIdx + 1u], 1u);
    }
}
)GLSL";

}  // namespace

std::string GpuSystemCompiler::computeStructuralKey(
    const CameraSystem& cameraSystem) {
  std::string key = "S(";
  appendTransformStructure(cameraSystem.system.transform, key);
  key += ");C(";
  if (cameraSystem.camera) {
    appendTransformStructure(cameraSystem.camera->transform, key);
  } else {
    key += "none";
  }
  key += ')';
  return key;
}

CompiledGpuSystem GpuSystemCompiler::compile(const CameraSystem& cameraSystem) {
  CompiledGpuSystem compiled;
  compiled.structuralKey = computeStructuralKey(cameraSystem);
  compiled.layout.structuralKey = compiled.structuralKey;

  std::ostringstream systemCode;
  std::ostringstream cameraCode;
  ShaderBuilder builder(compiled.layout);

  builder.emitTransform(
      systemCode, "        ", cameraSystem.system.transform, "sysIn", "sysOut",
      TransformTarget{TransformScope::System, TransformIndex()});
  if (cameraSystem.camera) {
    builder.emitTransform(
        cameraCode, "        ", cameraSystem.camera->transform, "camIn",
        "camOut", TransformTarget{TransformScope::Camera, TransformIndex()});
  }

  const uint32_t packedVec4Count =
      (std::max)(1u, (compiled.layout.packedFloatCount + 3u) / 4u);
  compiled.layout.packedVec4Count = packedVec4Count;
  compiled.layout.uniformBufferSize = kHeaderByteSize + packedVec4Count * 16u;

  std::ostringstream shader;
  appendComputeHeader(
      shader, "SystemParams",
      "    vec4 packedFloats[" + std::to_string(packedVec4Count) + "];\n");
  shader << kShaderHelpers << "\n";

  shader << R"GLSL(void main() {
    uint localPlotted = 0u;
    uint gid = gl_GlobalInvocationID.x;
    if (gid < u.particleCount) {
        GpuParticle gp = particlePool.particles[gid];
        vec3 p = gp.posColor.xyz;
        int lifetime = gp.lifeWarmupRng.x;
        int warmup = gp.lifeWarmupRng.y;

        CkRng rng;
        rng.ctr = uvec4(uint(gp.lifeWarmupRng.z), uint(gp.lifeWarmupRng.w), gid, 0u);
        // Mix gid with golden-ratio constant 0x9e3779b9 in unseeded mode so
        // each GPU thread receives an independent Philox key.
        rng.key = (u.seededMode != 0u)
                      ? uvec2(u.seedLo, u.seedHi)
                      : uvec2(u.seedLo ^ gid, u.seedHi ^ (gid * 0x9e3779b9u));
        rng.pool = uvec4(0u);
        rng.cursor = (u.seededMode != 0u) ? 0xffffffffu : 4u;
        rng.tickLo = u.tickOffsetLo;
        rng.tickHi = u.tickOffsetHi;
        rng.drawSubIndex = 0u;

        for (uint tick = 0u; tick < u.ticksPerInvocation; ++tick) {
            if (u.seededMode != 0u) {
                rng.tickLo = u.tickOffsetLo + tick;
                rng.tickHi = u.tickOffsetHi + (rng.tickLo < u.tickOffsetLo ? 1u : 0u);
                rng.drawSubIndex = 0u;
                rng.cursor = 0xffffffffu;
            }

            if (lifetime == 0) {
                p.x = ck_rand01(rng) * 2.0 - 1.0;
                p.y = ck_rand01(rng) * 2.0 - 1.0;
                p.z = ck_rand01(rng);
                lifetime = u.maxLifetime;
                warmup = u.minLifetime;
            }

            vec3 sysIn = p;
            vec3 sysOut;
            bool sysValid = true;
            uint ck_chosenBranch = 0u;
)GLSL";

  shader << systemCode.str();

  shader << R"GLSL(
            if (!sysValid || !ck_isfinite(sysOut.x) || !ck_isfinite(sysOut.y) ||
                !ck_isfinite(sysOut.z)) {
                p = sysOut;
                lifetime = 0;
                warmup = 0;
                continue;
            }

            p = sysOut;
            if (lifetime != -1) {
                lifetime -= 1;
            }
            if (warmup > 0) {
                warmup -= 1;
                continue;
            }

)GLSL";

  if (cameraSystem.camera) {
    shader << "            vec3 camIn = p;\n"
           << "            vec3 camOut;\n"
           << "            bool camValid = true;\n"
           << cameraCode.str()
           << "            if (!camValid || !ck_isfinite(camOut.x) || "
              "!ck_isfinite(camOut.y) ||\n"
           << "                !ck_isfinite(camOut.z)) {\n"
           << "                continue;\n"
           << "            }\n";
  } else {
    shader << "            vec3 camOut = p;\n";
  }

  shader << R"GLSL(
            localPlotted += 1u;

            float fx = camOut.x * u.halfMax + u.halfWidth;
            float fy = camOut.y * u.halfMax + u.halfHeight;
            if (fx >= 0.0 && fy >= 0.0 && fx < float(u.width) &&
                fy < float(u.height)) {
                uint ix = uint(fx);
                uint iy = uint(fy);
                if (ix < u.width && iy < u.height) {
                    // Sample 1024-texel LUT at texel centers to avoid edge bias.
                    float lutCoord =
                        (clamp(camOut.z, 0.0, 1.0) * 1023.0 + 0.5) / 1024.0;
                    vec4 rgba = clamp(
                        textureLod(colorMapLut, vec2(lutCoord, 0.5), 0.0),
                        vec4(0.0), vec4(1.0));
                    // 8 uint32 words/pixel = 4 channels (R, G, B, hits) stored
                    // as 64-bit unsigned fixed-point scaled by 2^24 (16777216).
                    uint base = (iy * u.width + ix) * 8u;
                    uint rFixed = uint(round(rgba.r * 16777216.0));
                    uint gFixed = uint(round(rgba.g * 16777216.0));
                    uint bFixed = uint(round(rgba.b * 16777216.0));
                    ck_atomicAdd64(base + 0u, rFixed);
                    ck_atomicAdd64(base + 2u, gFixed);
                    ck_atomicAdd64(base + 4u, bFixed);
                    ck_atomicAdd64(base + 6u, 16777216u);
                    if (ck_chosenBranch < 8u) {
                        atomicAdd(blendHits.counts[base + ck_chosenBranch], 1u);
                    }
                }
            }
        }

        particlePool.particles[gid].posColor = vec4(p, 0.0);
        particlePool.particles[gid].lifeWarmupRng = ivec4(
            lifetime, warmup, int(rng.ctr.x), int(rng.ctr.y));
    }

    // Parallel tree reduction across the 64-thread workgroup so only thread 0
    // issues the global 64-bit atomicAdd to CounterBuffer.
    s_plotted[gl_LocalInvocationIndex] = localPlotted;
    barrier();
    for (uint stride = 32u; stride > 0u; stride >>= 1u) {
        if (gl_LocalInvocationIndex < stride) {
            s_plotted[gl_LocalInvocationIndex] +=
                s_plotted[gl_LocalInvocationIndex + stride];
        }
        barrier();
    }
    if (gl_LocalInvocationIndex == 0u) {
        uint wgTotal = s_plotted[0];
        if (wgTotal > 0u) {
            uint old = atomicAdd(counter.plottedLo, wgTotal);
            if (old + wgTotal < old) {
                atomicAdd(counter.plottedHi, 1u);
            }
        }
    }
}
)GLSL";

  compiled.computeShaderSource = shader.str();
  return compiled;
}

std::string GpuSystemCompiler::initShaderSource() {
  std::ostringstream shader;
  appendComputeHeader(shader, "InitParams", "");
  shader << kInitComputeMain;
  return shader.str();
}

std::vector<uint8_t> GpuSystemCompiler::packUniforms(
    const UniformLayout& layout, const CameraSystem& cameraSystem,
    const GpuDispatchConfig& config) {
  if (computeStructuralKey(cameraSystem) != layout.structuralKey) {
    throw std::invalid_argument(
        "CameraSystem structure does not match UniformLayout");
  }

  const uint32_t vec4Count = (std::max)(1u, layout.packedVec4Count);
  std::vector<uint8_t> buffer(kHeaderByteSize + vec4Count * 16u, 0);

  UniformHeader header = {};
  header.width = config.width;
  header.height = config.height;
  header.minLifetime = cameraSystem.lifetime.min();
  header.maxLifetime = cameraSystem.lifetime.max();
  header.particleCount = config.particleCount;
  header.ticksPerInvocation = config.ticksPerInvocation;
  header.seededMode = config.seededMode ? 1u : 0u;
  header.reserved0 = 0u;
  header.seedLo = static_cast<uint32_t>(config.seed & 0xffffffffULL);
  header.seedHi = static_cast<uint32_t>(config.seed >> 32u);
  header.tickOffsetLo =
      static_cast<uint32_t>(config.tickOffset & 0xffffffffULL);
  header.tickOffsetHi = static_cast<uint32_t>(config.tickOffset >> 32u);
  header.halfMax =
      0.5f * static_cast<float>((std::max)(config.width, config.height));
  header.halfWidth = 0.5f * static_cast<float>(config.width);
  header.halfHeight = 0.5f * static_cast<float>(config.height);
  header.reserved1 = 0.0f;
  std::memcpy(buffer.data(), &header, sizeof(header));

  std::vector<float> packed(static_cast<size_t>(vec4Count) * 4u, 0.0f);

  const auto paramsFor = [&](TransformScope scope) -> const TransformParams& {
    if (scope == TransformScope::Camera) {
      if (!cameraSystem.camera) {
        throw std::invalid_argument(
            "UniformLayout expects camera transform params");
      }
      return cameraSystem.camera->params;
    }
    return cameraSystem.system.params;
  };

  for (const auto& slot : layout.affineSlots) {
    const auto& params = paramsFor(slot.target.scope);
    auto it = params.find(slot.target.index);
    if (it == params.end() || it->second.size() < 6u) {
      throw MissingParameterError(it == params.end() ? 0 : it->second.size());
    }
    for (size_t i = 0; i < 6u; ++i) {
      packed[slot.floatOffset + i] = it->second[i];
    }
  }

  for (const auto& slot : layout.paramSlots) {
    const auto& params = paramsFor(slot.target.scope);
    auto it = params.find(slot.target.index);
    if (it == params.end() || slot.paramIndex >= it->second.size()) {
      throw MissingParameterError(slot.paramIndex);
    }
    packed[slot.floatOffset] = it->second[slot.paramIndex];
  }

  size_t rcCursor = 0;
  size_t wsCursor = 0;
  WeightCollector sysWeights(TransformScope::System, layout, rcCursor, wsCursor,
                             packed);
  sysWeights.collectTransform(cameraSystem.system.transform, TransformIndex());
  if (cameraSystem.camera) {
    WeightCollector camWeights(TransformScope::Camera, layout, rcCursor,
                               wsCursor, packed);
    camWeights.collectTransform(cameraSystem.camera->transform,
                                TransformIndex());
  }
  if (rcCursor != layout.randomChoiceSlots.size() ||
      wsCursor != layout.weightedSumSlots.size()) {
    throw std::invalid_argument("UniformLayout weight slot count mismatch");
  }

  std::memcpy(buffer.data() + kHeaderByteSize, packed.data(),
              packed.size() * sizeof(float));
  return buffer;
}

}  // namespace chaoskit::core
