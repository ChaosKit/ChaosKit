#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <rhi/qshader.h>
#include <QByteArray>
#include <QString>
#include <magic_enum/magic_enum.hpp>

#include <cstdint>
#include <optional>
#include <vector>

#include "RhiComputeEngine.h"
#include "RhiShaderBaker.h"
#include "RhiToneMapper.h"
#include "ast/AffineTransform.h"
#include "ast/Expression.h"
#include "ast/Formula.h"
#include "ast/Input.h"
#include "ast/MultiStepTransform.h"
#include "ast/RandomChoiceTransform.h"
#include "ast/Transform.h"
#include "ast/WeightedSumTransform.h"
#include "ast/helpers.h"
#include "core/CameraSystem.h"
#include "core/GpuSystemCompiler.h"
#include "core/Lifetime.h"
#include "core/TransformIndex.h"
#include "core/TransformParams.h"
#include "core/TransformSystem.h"
#include "library/ColoringMethodType.h"
#include "library/FormulaType.h"
#include "library/util.h"

namespace chaoskit::ui {
namespace {

core::CameraSystem buildBlendSystem(library::FormulaType formulaType,
                                    library::ColoringMethodType coloringType,
                                    bool withCamera) {
  const ast::Formula formulaAst = library::source(formulaType);
  const uint32_t formulaParamCount = library::paramCount(formulaType);
  std::vector<float> formulaParams = library::exampleParams(formulaType);
  if (formulaParams.size() < formulaParamCount) {
    formulaParams.resize(formulaParamCount, 1.0f);
  }

  const ast::Expression colorExpr = library::source(coloringType);
  const uint32_t colorParamCount = library::paramCount(coloringType);

  ast::Transform weightedSum(
      ast::WeightedSumTransform({{ast::Transform(formulaAst), 1.0}}));
  ast::Transform blend(ast::MultiStepTransform(
                           {ast::Transform(ast::AffineTransform{}), weightedSum,
                            ast::Transform(ast::AffineTransform{})}),
                       colorExpr);

  core::TransformParams params;
  params[core::TransformIndex{0}] = std::vector<float>(colorParamCount, 0.5f);
  params[core::TransformIndex{0, 0}] = {1.f, 0.f, 0.f, 0.f, 1.f, 0.f};
  params[core::TransformIndex{0, 1, 0}] = formulaParams;
  params[core::TransformIndex{0, 2}] = {1.f, 0.f, 0.f, 0.f, 1.f, 0.f};

  ast::Transform root(ast::RandomChoiceTransform({{blend, 1.0}}));
  std::optional<core::TransformSystem> camera = std::nullopt;
  if (withCamera) {
    camera = core::TransformSystem{
        ast::Transform(
            ast::MultiStepTransform({ast::Transform(ast::AffineTransform{}),
                                     ast::Transform(ast::WeightedSumTransform(
                                         {{ast::Transform(library::source(
                                               library::FormulaType::Linear)),
                                           1.0}}))})),
        {
            {core::TransformIndex{0}, {1.f, 0.f, 0.f, 0.f, 1.f, 0.f}},
        }};
  }
  return core::CameraSystem{core::TransformSystem{root, params}, camera,
                            core::Lifetime(1, 10)};
}

TEST(ShaderBakerTest, CompilesAndBakesEveryFormulaAndColoringMethod) {
  for (library::FormulaType formulaType :
       magic_enum::enum_values<library::FormulaType>()) {
    if (formulaType == library::FormulaType::Invalid) {
      continue;
    }
    for (library::ColoringMethodType coloringType :
         magic_enum::enum_values<library::ColoringMethodType>()) {
      for (bool withCamera : {false, true}) {
        const core::CameraSystem system =
            buildBlendSystem(formulaType, coloringType, withCamera);
        QString error;

        const core::CompiledGpuSystem compiled =
            core::GpuSystemCompiler::compile(system);
        const QShader shader = RhiShaderBaker::bake(
            QShader::ComputeStage,
            QByteArray::fromStdString(compiled.computeShaderSource), &error);

        EXPECT_TRUE(shader.isValid())
            << "Failed baking formula="
            << std::string(magic_enum::enum_name(formulaType))
            << " coloring=" << std::string(magic_enum::enum_name(coloringType))
            << " withCamera=" << withCamera << " error=" << error.toStdString();
        EXPECT_TRUE(error.isEmpty()) << error.toStdString();
      }
    }
  }
}

TEST(ShaderBakerTest, CompilesAndBakesAllUnaryAndBinaryAstOperators) {
  using namespace ast::helpers;

  const ast::Input ix(ast::Input::X);
  const ast::Input iy(ast::Input::Y);
  const ast::Expression allUnary = sin(ix) + cos(iy) + tan(ix) + (-ix) +
                                   sqrt(abs(ix)) + atan(iy) + trunc(ix) +
                                   exp(ix) + floor(iy) + ceil(ix) + signum(iy) +
                                   (!ix) + frac(iy) + sinh(ix) + cosh(iy);
  const ast::Expression allBinary = ((ix + iy) - (ix * iy)) / (abs(iy) + 1.f) +
                                    pow(ix, 3.f) + (ix % (abs(iy) + 1.f)) +
                                    (gt(ix, 0.f) && lt(iy, 0.f)) +
                                    (eq(ix, iy) || lte(ix, iy)) + gte(ix, iy) +
                                    distance(ix, iy) + atan2(iy, ix) + random();
  const core::CameraSystem sys = {
      core::TransformSystem{ast::Transform(ast::Formula{allUnary, allBinary}),
                            {}},
      std::nullopt,
      core::Lifetime(),
  };
  QString error;

  const core::CompiledGpuSystem compiled =
      core::GpuSystemCompiler::compile(sys);
  const QShader shader = RhiShaderBaker::bake(
      QShader::ComputeStage,
      QByteArray::fromStdString(compiled.computeShaderSource), &error);

  EXPECT_TRUE(shader.isValid()) << error.toStdString();
  EXPECT_TRUE(error.isEmpty()) << error.toStdString();
}

TEST(ShaderBakerTest, BakesClearComputeShader) {
  QString error;

  const QShader shader = RhiShaderBaker::bake(
      QShader::ComputeStage, RhiComputeEngine::clearShaderSource(), &error);

  EXPECT_TRUE(shader.isValid()) << error.toStdString();
  EXPECT_TRUE(error.isEmpty()) << error.toStdString();
}

TEST(ShaderBakerTest, BakesInitComputeShader) {
  QString error;

  const QShader shader = RhiShaderBaker::bake(
      QShader::ComputeStage, RhiComputeEngine::initShaderSource(), &error);

  EXPECT_TRUE(shader.isValid()) << error.toStdString();
  EXPECT_TRUE(error.isEmpty()) << error.toStdString();
}

TEST(ShaderBakerTest, BakesSsboVertexShader) {
  QString error;

  const QShader shader = RhiToneMapper::bakeSsboVertexShader(&error);

  EXPECT_TRUE(shader.isValid()) << error.toStdString();
  EXPECT_TRUE(error.isEmpty()) << error.toStdString();
}

TEST(ShaderBakerTest, BakesSsboFragmentShader) {
  QString error;

  const QShader shader = RhiToneMapper::bakeSsboFragmentShader(&error);

  EXPECT_TRUE(shader.isValid()) << error.toStdString();
  EXPECT_TRUE(error.isEmpty()) << error.toStdString();
}

}  // namespace
}  // namespace chaoskit::ui
