#include "RhiToneMapper.h"

#include <rhi/qshaderbaker.h>
#include <QByteArray>
#include <QColor>
#include <QMatrix4x4>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

#include "RhiShaderBaker.h"
#include "core/Color.h"
#include "core/HistogramBuffer.h"

namespace chaoskit::ui {

namespace {

constexpr float kQuadVertices[] = {
    -1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f,
    -1.0f, 1.0f,  1.0f, -1.0f, 1.0f,  1.0f,
};

struct ToneMapUniforms {
  float clipSpaceCorr[16];
  float gamma;
  float exposure;
  float vibrancy;
  float invDensityScale;
};

struct SsboToneMapUniforms {
  float clipSpaceCorr[16];
  float gamma;
  float exposure;
  float vibrancy;
  uint32_t width;
  uint32_t height;
  uint32_t xrayMode;
  int32_t xrayBranch;
  uint32_t pad0;
  float xrayTintR;
  float xrayTintG;
  float xrayTintB;
  float pad1;
};

static_assert(sizeof(ToneMapUniforms) == 80);
static_assert(sizeof(SsboToneMapUniforms) == 112);
static_assert(sizeof(core::Color) == 4 * sizeof(float));

constexpr char kToneMapVertexShader[] = R"GLSL(
#version 450

layout(location = 0) in vec2 pos;
layout(location = 0) out vec2 vUv;

layout(std140, binding = 0) uniform Params {
    mat4 clipSpaceCorr;
    float gamma;
    float exposure;
    float vibrancy;
    float invDensityScale;
} u;

void main() {
    vUv = pos * 0.5 + 0.5;
    gl_Position = u.clipSpaceCorr * vec4(pos, 0.0, 1.0);
}
)GLSL";

constexpr char kSsboToneMapVertexShader[] = R"GLSL(
#version 450

layout(location = 0) in vec2 pos;
layout(location = 0) out vec2 vUv;

layout(std140, binding = 0) uniform Params {
    mat4 clipSpaceCorr;
    float gamma;
    float exposure;
    float vibrancy;
    uint width;
    uint height;
    uint xrayMode;
    int xrayBranch;
    uint pad0;
    float xrayTintR;
    float xrayTintG;
    float xrayTintB;
    float pad1;
} u;

void main() {
    vUv = pos * 0.5 + 0.5;
    gl_Position = u.clipSpaceCorr * vec4(pos, 0.0, 1.0);
}
)GLSL";

constexpr char kToneMapCurveGlsl[] = R"GLSL(
const float kLog10 = 2.302585092994046;

float logmap(float x) {
    return log(x + 1.0) / kLog10;
}

float safePow(float base, float exponent) {
    return base > 0.0 ? pow(base, exponent) : 0.0;
}

vec4 applyToneMapCurve(vec4 rawPoint, float invDensityScale) {
    if (invDensityScale <= 0.0 || rawPoint.w <= 0.0) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }

    vec4 point = rawPoint * invDensityScale;
    float intensity = point.w * exp(-u.exposure + 1.0);
    if (intensity <= 0.0) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }

    float scale = logmap(intensity) / intensity;
    vec4 scaledPoint = point * scale;
    if (scaledPoint.w <= 0.0) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }

    vec4 vibrantPoint = vec4(
        safePow(scaledPoint.x, u.gamma),
        safePow(scaledPoint.y, u.gamma),
        safePow(scaledPoint.z, u.gamma),
        safePow(scaledPoint.w, u.gamma));
    float gammaScale = vibrantPoint.w / scaledPoint.w;
    vec4 nonvibrantPoint = scaledPoint * gammaScale;

    vec3 newColor =
        (nonvibrantPoint + (vibrantPoint - nonvibrantPoint) * u.vibrancy).xyz;
    return vec4(clamp(newColor, 0.0, 1.0), 1.0);
}
)GLSL";

constexpr char kToneMapFragmentHeader[] = R"GLSL(
#version 450

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Params {
    mat4 clipSpaceCorr;
    float gamma;
    float exposure;
    float vibrancy;
    float invDensityScale;
} u;

layout(binding = 1) uniform sampler2D histogramTex;
)GLSL";

constexpr char kToneMapFragmentMain[] = R"GLSL(
void main() {
    vec4 rawPoint = texture(histogramTex, vUv);
    fragColor = applyToneMapCurve(rawPoint, u.invDensityScale);
}
)GLSL";

constexpr char kSsboToneMapFragmentHeader[] = R"GLSL(
#version 450

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Params {
    mat4 clipSpaceCorr;
    float gamma;
    float exposure;
    float vibrancy;
    uint width;
    uint height;
    uint xrayMode;
    int xrayBranch;
    uint pad0;
    float xrayTintR;
    float xrayTintG;
    float xrayTintB;
    float pad1;
} u;

layout(std430, binding = 1) readonly buffer HistogramBuffer {
    uint words[];
} hist;

layout(std430, binding = 2) readonly buffer CounterBuffer {
    uint plottedLo;
    uint plottedHi;
    uint pad0;
    uint pad1;
} counter;

layout(std430, binding = 3) readonly buffer BlendHitsBuffer {
    uint counts[];
} blendHits;

float decodeFixed64(uint lo, uint hi) {
    return float(hi) * 256.0 + float(lo) * 5.9604644775390625e-8;
}
)GLSL";

constexpr char kSsboToneMapFragmentMain[] = R"GLSL(
void main() {
    float pixelCount = float(u.width) * float(u.height);
    float totalPlotted =
        float(counter.plottedHi) * 4294967296.0 + float(counter.plottedLo);
    float currentIpp = pixelCount > 0.0 ? (totalPlotted / pixelCount) : 0.0;
    if (currentIpp <= 0.0 || u.width == 0u || u.height == 0u) {
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    int ix = clamp(int(vUv.x * float(u.width)), 0, int(u.width) - 1);
    int iy = clamp(int(vUv.y * float(u.height)), 0, int(u.height) - 1);
    uint base = (uint(iy) * u.width + uint(ix)) * 8u;

    vec4 rawPoint = vec4(
        decodeFixed64(hist.words[base + 0u], hist.words[base + 1u]),
        decodeFixed64(hist.words[base + 2u], hist.words[base + 3u]),
        decodeFixed64(hist.words[base + 4u], hist.words[base + 5u]),
        decodeFixed64(hist.words[base + 6u], hist.words[base + 7u]));

    vec4 color = applyToneMapCurve(rawPoint, 100.0 / currentIpp);
    if (u.xrayMode != 0u && rawPoint.w > 0.0) {
        float share = 0.0;
        if (u.xrayBranch >= 0 && u.xrayBranch < 8) {
            uint targetHits = blendHits.counts[base + uint(u.xrayBranch)];
            share = clamp(float(targetHits) / max(rawPoint.w, 1.0), 0.0, 1.0);
        }
        float lum = dot(color.rgb, vec3(0.299, 0.587, 0.114)) * 0.22;
        vec3 dimmed = vec3(lum, lum, lum * 1.15);
        vec3 tint = vec3(u.xrayTintR, u.xrayTintG, u.xrayTintB);
        vec3 highlighted = min(vec3(1.0), color.rgb * 1.14 + tint * 0.22);
        float w = smoothstep(0.02, 0.65, share);
        color.rgb = mix(dimmed, highlighted, w);
    }
    fragColor = color;
}
)GLSL";

QByteArray toneMapFragmentShaderSource() {
  QByteArray source(kToneMapFragmentHeader);
  source.append(kToneMapCurveGlsl);
  source.append(kToneMapFragmentMain);
  return source;
}

QByteArray ssboToneMapFragmentShaderSource() {
  QByteArray source(kSsboToneMapFragmentHeader);
  source.append(kToneMapCurveGlsl);
  source.append(kSsboToneMapFragmentMain);
  return source;
}

QShader bakeQuadShader(QShader::Stage stage, const QByteArray& glslSource,
                       QString* errorMessage) {
  QShaderBaker baker;
  baker.setSourceString(glslSource, stage);
  baker.setGeneratedShaderVariants({QShader::StandardShader});
  baker.setGeneratedShaders({
      {QShader::SpirvShader, QShaderVersion(100)},
      {QShader::MslShader, QShaderVersion(12)},
      {QShader::HlslShader, QShaderVersion(50)},
      {QShader::GlslShader, QShaderVersion(430)},
  });
  QShader shader = baker.bake();
  if (!shader.isValid() && errorMessage != nullptr) {
    *errorMessage = baker.errorMessage();
  }
  return shader;
}

std::unique_ptr<QRhiGraphicsPipeline> createQuadPipeline(
    QRhi* rhi, const QShader& vertexShader, const QShader& fragmentShader,
    QRhiShaderResourceBindings* srb, QRhiRenderPassDescriptor* renderPassDesc,
    int sampleCount, const QString& errorLabel, QString* errorMessage) {
  std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
  if (!pipeline) {
    if (errorMessage != nullptr) {
      *errorMessage = errorLabel;
    }
    return nullptr;
  }

  pipeline->setShaderStages({
      {QRhiShaderStage::Vertex, vertexShader},
      {QRhiShaderStage::Fragment, fragmentShader},
  });

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({{2 * sizeof(float)}});
  inputLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
  pipeline->setVertexInputLayout(inputLayout);

  pipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  pipeline->setCullMode(QRhiGraphicsPipeline::None);
  pipeline->setTargetBlends({QRhiGraphicsPipeline::TargetBlend{}});
  pipeline->setSampleCount(sampleCount);
  pipeline->setShaderResourceBindings(srb);
  pipeline->setRenderPassDescriptor(renderPassDesc);

  if (!pipeline->create()) {
    if (errorMessage != nullptr) {
      *errorMessage = errorLabel;
    }
    return nullptr;
  }
  return pipeline;
}

void setErrorMessage(QString* errorMessage, const QString& message) {
  if (errorMessage != nullptr) {
    *errorMessage = message;
  }
}

}  // namespace

RhiToneMapper::~RhiToneMapper() { releaseResources(); }

bool RhiToneMapper::initialize(QRhi* rhi,
                               QRhiRenderPassDescriptor* renderPassDesc,
                               int sampleCount, QString* errorMessage) {
  if (rhi == nullptr || renderPassDesc == nullptr) {
    setErrorMessage(errorMessage,
                    QStringLiteral("Invalid QRhi or render pass descriptor"));
    return false;
  }

  if (rhi_ != rhi) {
    releaseResources();
    rhi_ = rhi;
  }

  if (!ensureShadersBaked(errorMessage)) {
    return false;
  }
  if (!ensureSharedResources(errorMessage)) {
    return false;
  }
  return ensurePipeline(renderPassDesc, sampleCount, errorMessage);
}

void RhiToneMapper::releaseResources() {
  ssboPipeline_.reset();
  ssboSrb_.reset();
  ssboUniformBuffer_.reset();
  ssboBoundHistogram_ = nullptr;
  ssboBoundCounter_ = nullptr;
  ssboBoundBlendHits_ = nullptr;
  ssboRenderPassFormat_.clear();
  ssboSampleCount_ = 1;

  pipeline_.reset();
  srb_.reset();
  histogramTexture_.reset();
  sampler_.reset();
  uniformBuffer_.reset();
  vertexBuffer_.reset();
  renderPassFormat_.clear();
  sampleCount_ = 1;
  vertexBufferUploaded_ = false;
  emptyHistogramUploaded_ = false;
  rhi_ = nullptr;
}

void RhiToneMapper::setGamma(float gamma) { gamma_ = gamma; }

void RhiToneMapper::setExposure(float exposure) { exposure_ = exposure; }

void RhiToneMapper::setVibrancy(float vibrancy) { vibrancy_ = vibrancy; }

void RhiToneMapper::setXrayState(bool enabled, int branchIndex,
                                 const QColor& tintColor) {
  xrayEnabled_ = enabled;
  xrayBranch_ = branchIndex;
  if (tintColor.isValid()) {
    xrayTintR_ = static_cast<float>(tintColor.redF());
    xrayTintG_ = static_cast<float>(tintColor.greenF());
    xrayTintB_ = static_cast<float>(tintColor.blueF());
  }
}

bool RhiToneMapper::ensureShadersBaked(QString* errorMessage) {
  if (vertexShader_.isValid() && fragmentShader_.isValid()) {
    return true;
  }

  vertexShader_ = RhiShaderBaker::bake(
      QShader::VertexStage, QByteArray(kToneMapVertexShader), errorMessage);
  if (!vertexShader_.isValid()) {
    return false;
  }

  fragmentShader_ = RhiShaderBaker::bake(
      QShader::FragmentStage, toneMapFragmentShaderSource(), errorMessage);
  return fragmentShader_.isValid();
}

bool RhiToneMapper::recreateHistogramTexture(const QSize& size,
                                             QString* errorMessage) {
  histogramTexture_.reset(rhi_->newTexture(QRhiTexture::RGBA32F, size));
  if (!histogramTexture_ || !histogramTexture_->create()) {
    histogramTexture_.reset();
    setErrorMessage(errorMessage,
                    QStringLiteral("Failed to create histogram texture"));
    return false;
  }
  emptyHistogramUploaded_ = false;
  srb_->setBindings({
      QRhiShaderResourceBinding::uniformBuffer(
          0,
          QRhiShaderResourceBinding::VertexStage |
              QRhiShaderResourceBinding::FragmentStage,
          uniformBuffer_.get()),
      QRhiShaderResourceBinding::sampledTexture(
          1, QRhiShaderResourceBinding::FragmentStage, histogramTexture_.get(),
          sampler_.get()),
  });
  if (!srb_->create()) {
    setErrorMessage(errorMessage,
                    QStringLiteral("Failed to create tone map bindings"));
    return false;
  }
  return true;
}

bool RhiToneMapper::ensureSharedResources(QString* errorMessage) {
  if (!vertexBuffer_) {
    vertexBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Immutable,
                                        QRhiBuffer::VertexBuffer,
                                        sizeof(kQuadVertices)));
    if (!vertexBuffer_ || !vertexBuffer_->create()) {
      setErrorMessage(errorMessage,
                      QStringLiteral("Failed to create quad vertex buffer"));
      return false;
    }
    vertexBufferUploaded_ = false;
  }

  if (!uniformBuffer_) {
    uniformBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Dynamic,
                                         QRhiBuffer::UniformBuffer,
                                         sizeof(ToneMapUniforms)));
    if (!uniformBuffer_ || !uniformBuffer_->create()) {
      setErrorMessage(
          errorMessage,
          QStringLiteral("Failed to create tone map uniform buffer"));
      return false;
    }
  }

  if (!sampler_) {
    sampler_.reset(rhi_->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                    QRhiSampler::None, QRhiSampler::ClampToEdge,
                                    QRhiSampler::ClampToEdge));
    if (!sampler_ || !sampler_->create()) {
      setErrorMessage(errorMessage,
                      QStringLiteral("Failed to create histogram sampler"));
      return false;
    }
  }

  if (!srb_) {
    srb_.reset(rhi_->newShaderResourceBindings());
    if (!srb_) {
      setErrorMessage(
          errorMessage,
          QStringLiteral("Failed to allocate tone map resource bindings"));
      return false;
    }
  }

  if (!histogramTexture_ &&
      !recreateHistogramTexture(QSize(1, 1), errorMessage)) {
    return false;
  }

  return true;
}

bool RhiToneMapper::ensurePipeline(QRhiRenderPassDescriptor* renderPassDesc,
                                   int sampleCount, QString* errorMessage) {
  const QList<quint32> rpFormat = renderPassDesc->serializedFormat();
  if (pipeline_ && sampleCount_ == sampleCount &&
      renderPassFormat_ == rpFormat) {
    return true;
  }

  pipeline_ = createQuadPipeline(
      rhi_, vertexShader_, fragmentShader_, srb_.get(), renderPassDesc,
      sampleCount, QStringLiteral("Failed to create tone map pipeline"),
      errorMessage);
  if (!pipeline_) {
    return false;
  }

  renderPassFormat_ = rpFormat;
  sampleCount_ = sampleCount;
  return true;
}

bool RhiToneMapper::updateHistogramTexture(
    const core::HistogramBuffer* histogramToUpload,
    QRhiResourceUpdateBatch* updates, QString* errorMessage) {
  const bool hasValidHistogram = histogramToUpload != nullptr &&
                                 histogramToUpload->width() > 0 &&
                                 histogramToUpload->height() > 0;

  if (hasValidHistogram) {
    const QSize desiredSize(static_cast<int>(histogramToUpload->width()),
                            static_cast<int>(histogramToUpload->height()));
    if (!histogramTexture_ || histogramTexture_->pixelSize() != desiredSize) {
      if (!recreateHistogramTexture(desiredSize, errorMessage)) {
        return false;
      }
    }

    const quint32 byteSize =
        static_cast<quint32>(histogramToUpload->size() * sizeof(core::Color));
    QRhiTextureSubresourceUploadDescription subres(histogramToUpload->data(),
                                                   byteSize);
    subres.setDataStride(
        static_cast<quint32>(histogramToUpload->width() * sizeof(core::Color)));
    updates->uploadTexture(
        histogramTexture_.get(),
        QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, subres)));
    return true;
  }

  if (!histogramTexture_ || histogramTexture_->pixelSize() != QSize(1, 1)) {
    if (!recreateHistogramTexture(QSize(1, 1), errorMessage)) {
      return false;
    }
  }

  if (!emptyHistogramUploaded_ || histogramToUpload != nullptr) {
    const core::Color zero = core::Color::zero();
    QRhiTextureSubresourceUploadDescription subres(&zero, sizeof(zero));
    subres.setDataStride(sizeof(zero));
    updates->uploadTexture(
        histogramTexture_.get(),
        QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, subres)));
    emptyHistogramUploaded_ = true;
  }

  return true;
}

void RhiToneMapper::submitQuadPass(QRhiCommandBuffer* cb,
                                   QRhiRenderTarget* renderTarget,
                                   QRhiGraphicsPipeline* pipeline,
                                   QRhiShaderResourceBindings* srb,
                                   QRhiResourceUpdateBatch* updates,
                                   QRhiResourceUpdateBatch* endPassUpdates) {
  if (!vertexBufferUploaded_) {
    updates->uploadStaticBuffer(vertexBuffer_.get(), kQuadVertices);
    vertexBufferUploaded_ = true;
  }

  const QSize targetSize = renderTarget->pixelSize();
  cb->beginPass(renderTarget, QColor(0, 0, 0, 255), {1.0f, 0}, updates);
  cb->setGraphicsPipeline(pipeline);
  cb->setViewport(QRhiViewport(0.0f, 0.0f,
                               static_cast<float>(targetSize.width()),
                               static_cast<float>(targetSize.height())));
  cb->setShaderResources(srb);
  const QRhiCommandBuffer::VertexInput vbufBinding(vertexBuffer_.get(), 0);
  cb->setVertexInput(0, 1, &vbufBinding);
  cb->draw(6);
  cb->endPass(endPassUpdates);
}

bool RhiToneMapper::render(QRhiCommandBuffer* cb,
                           QRhiRenderTarget* renderTarget,
                           const core::HistogramBuffer* histogramToUpload,
                           uint64_t plottedIterations,
                           QRhiResourceUpdateBatch* endPassUpdates,
                           QString* errorMessage) {
  if (rhi_ == nullptr || cb == nullptr || renderTarget == nullptr ||
      !pipeline_ || renderTarget->pixelSize().isEmpty()) {
    if (endPassUpdates != nullptr) {
      endPassUpdates->release();
    }
    setErrorMessage(
        errorMessage,
        QStringLiteral("Tone mapper is not initialized or render target is "
                       "invalid"));
    return false;
  }

  QRhiResourceUpdateBatch* updates = rhi_->nextResourceUpdateBatch();
  if (!updateHistogramTexture(histogramToUpload, updates, errorMessage)) {
    updates->release();
    if (endPassUpdates != nullptr) {
      endPassUpdates->release();
    }
    return false;
  }

  const QSize targetSize = renderTarget->pixelSize();
  const QSize histSize =
      (histogramToUpload != nullptr && histogramToUpload->width() > 0 &&
       histogramToUpload->height() > 0)
          ? QSize(static_cast<int>(histogramToUpload->width()),
                  static_cast<int>(histogramToUpload->height()))
          : (histogramTexture_ && histogramTexture_->pixelSize() != QSize(1, 1)
                 ? histogramTexture_->pixelSize()
                 : targetSize);
  const uint64_t pixelCount =
      static_cast<uint64_t>((std::max)(0, histSize.width())) *
      static_cast<uint64_t>((std::max)(0, histSize.height()));
  const double currentIpp = pixelCount > 0
                                ? static_cast<double>(plottedIterations) /
                                      static_cast<double>(pixelCount)
                                : 0.0;
  const float invDensityScale =
      currentIpp > 0.0 ? static_cast<float>(100.0 / currentIpp) : 0.0f;

  ToneMapUniforms uniforms = {};
  const QMatrix4x4 corr = rhi_->clipSpaceCorrMatrix();
  std::memcpy(uniforms.clipSpaceCorr, corr.constData(),
              sizeof(uniforms.clipSpaceCorr));
  uniforms.gamma = gamma_;
  uniforms.exposure = exposure_;
  uniforms.vibrancy = vibrancy_;
  uniforms.invDensityScale = invDensityScale;

  updates->updateDynamicBuffer(uniformBuffer_.get(), 0, sizeof(uniforms),
                               &uniforms);

  submitQuadPass(cb, renderTarget, pipeline_.get(), srb_.get(), updates,
                 endPassUpdates);
  return true;
}

QShader RhiToneMapper::bakeSsboVertexShader(QString* errorMessage) {
  return bakeQuadShader(QShader::VertexStage,
                        QByteArray(kSsboToneMapVertexShader), errorMessage);
}

QShader RhiToneMapper::bakeSsboFragmentShader(QString* errorMessage) {
  return bakeQuadShader(QShader::FragmentStage,
                        ssboToneMapFragmentShaderSource(), errorMessage);
}

bool RhiToneMapper::ensureSsboShadersBaked(QString* errorMessage) {
  if (ssboVertexShader_.isValid() && ssboFragmentShader_.isValid()) {
    return true;
  }
  ssboVertexShader_ = bakeSsboVertexShader(errorMessage);
  if (!ssboVertexShader_.isValid()) {
    return false;
  }
  ssboFragmentShader_ = bakeSsboFragmentShader(errorMessage);
  return ssboFragmentShader_.isValid();
}

bool RhiToneMapper::ensureSsboResources(
    QRhiRenderPassDescriptor* renderPassDesc, int sampleCount,
    QRhiBuffer* histogramBuffer, QRhiBuffer* counterBuffer,
    QRhiBuffer* blendHitsBuffer, QString* errorMessage) {
  if (!ensureSsboShadersBaked(errorMessage)) {
    return false;
  }
  if (!ensureSharedResources(errorMessage)) {
    return false;
  }

  if (!ssboUniformBuffer_) {
    ssboUniformBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Dynamic,
                                             QRhiBuffer::UniformBuffer,
                                             sizeof(SsboToneMapUniforms)));
    if (!ssboUniformBuffer_ || !ssboUniformBuffer_->create()) {
      setErrorMessage(
          errorMessage,
          QStringLiteral("Failed to create SSBO tone map uniform buffer"));
      return false;
    }
  }

  if (!ssboSrb_) {
    ssboSrb_.reset(rhi_->newShaderResourceBindings());
    if (!ssboSrb_) {
      setErrorMessage(
          errorMessage,
          QStringLiteral("Failed to allocate SSBO tone map bindings"));
      return false;
    }
    ssboBoundHistogram_ = nullptr;
    ssboBoundCounter_ = nullptr;
    ssboBoundBlendHits_ = nullptr;
  }

  QRhiBuffer* effectiveBlendHits =
      blendHitsBuffer != nullptr ? blendHitsBuffer : histogramBuffer;
  if (ssboBoundHistogram_ != histogramBuffer ||
      ssboBoundCounter_ != counterBuffer ||
      ssboBoundBlendHits_ != effectiveBlendHits) {
    ssboSrb_->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0,
            QRhiShaderResourceBinding::VertexStage |
                QRhiShaderResourceBinding::FragmentStage,
            ssboUniformBuffer_.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, QRhiShaderResourceBinding::FragmentStage, histogramBuffer),
        QRhiShaderResourceBinding::bufferLoad(
            2, QRhiShaderResourceBinding::FragmentStage, counterBuffer),
        QRhiShaderResourceBinding::bufferLoad(
            3, QRhiShaderResourceBinding::FragmentStage, effectiveBlendHits),
    });
    if (!ssboSrb_->create()) {
      setErrorMessage(
          errorMessage,
          QStringLiteral("Failed to create SSBO tone map resource bindings"));
      return false;
    }
    ssboBoundHistogram_ = histogramBuffer;
    ssboBoundCounter_ = counterBuffer;
    ssboBoundBlendHits_ = effectiveBlendHits;
  }

  const QList<quint32> rpFormat = renderPassDesc->serializedFormat();
  if (ssboPipeline_ && ssboSampleCount_ == sampleCount &&
      ssboRenderPassFormat_ == rpFormat) {
    return true;
  }

  ssboPipeline_ = createQuadPipeline(
      rhi_, ssboVertexShader_, ssboFragmentShader_, ssboSrb_.get(),
      renderPassDesc, sampleCount,
      QStringLiteral("Failed to create SSBO tone map pipeline"), errorMessage);
  if (!ssboPipeline_) {
    return false;
  }

  ssboRenderPassFormat_ = rpFormat;
  ssboSampleCount_ = sampleCount;
  return true;
}

bool RhiToneMapper::renderFromSsbo(
    QRhiCommandBuffer* cb, QRhiRenderTarget* renderTarget,
    QRhiBuffer* histogramBuffer, QRhiBuffer* counterBuffer,
    const QSize& histogramSize, QRhiResourceUpdateBatch* endPassUpdates,
    QString* errorMessage, QRhiBuffer* blendHitsBuffer) {
  if (rhi_ == nullptr || cb == nullptr || renderTarget == nullptr ||
      histogramBuffer == nullptr || counterBuffer == nullptr ||
      histogramSize.isEmpty() || renderTarget->pixelSize().isEmpty()) {
    if (endPassUpdates != nullptr) {
      endPassUpdates->release();
    }
    setErrorMessage(
        errorMessage,
        QStringLiteral("Invalid SSBO tone mapping arguments or render target"));
    return false;
  }

  if (!ensureSsboResources(renderTarget->renderPassDescriptor(),
                           renderTarget->sampleCount(), histogramBuffer,
                           counterBuffer, blendHitsBuffer, errorMessage)) {
    if (endPassUpdates != nullptr) {
      endPassUpdates->release();
    }
    return false;
  }

  QRhiResourceUpdateBatch* updates = rhi_->nextResourceUpdateBatch();
  SsboToneMapUniforms uniforms = {};
  const QMatrix4x4 corr = rhi_->clipSpaceCorrMatrix();
  std::memcpy(uniforms.clipSpaceCorr, corr.constData(),
              sizeof(uniforms.clipSpaceCorr));
  uniforms.gamma = gamma_;
  uniforms.exposure = exposure_;
  uniforms.vibrancy = vibrancy_;
  uniforms.width = static_cast<uint32_t>(histogramSize.width());
  uniforms.height = static_cast<uint32_t>(histogramSize.height());
  uniforms.xrayMode = (xrayEnabled_ && blendHitsBuffer != nullptr) ? 1u : 0u;
  uniforms.xrayBranch = static_cast<int32_t>(xrayBranch_);
  uniforms.xrayTintR = xrayTintR_;
  uniforms.xrayTintG = xrayTintG_;
  uniforms.xrayTintB = xrayTintB_;

  updates->updateDynamicBuffer(ssboUniformBuffer_.get(), 0, sizeof(uniforms),
                               &uniforms);

  submitQuadPass(cb, renderTarget, ssboPipeline_.get(), ssboSrb_.get(), updates,
                 endPassUpdates);
  return true;
}

}  // namespace chaoskit::ui
