#include <gmock/gmock.h>
#include <QSignalSpy>
#include <memory>
#include <string>
#include <vector>
#include "ModelFactory.h"
#include "SystemModel.h"
#include "core/SystemParticle.h"
#include "ui/storage/conversions.h"
#include "ui/storage/defaults.h"

namespace chaoskit::ui {

using namespace ::testing;

class SystemModelTest : public Test {
 protected:
  void SetUp() override {
    systemProto_ = std::make_unique<System>();
    systemProto_->set_min_lifetime(0);
    systemProto_->set_max_lifetime(core::SystemParticle::INFINITE_LIFETIME);

    model_ = std::make_unique<SystemModel>(&factory_);
    model_->setProto(systemProto_.get());
  }

  ModelFactory factory_;
  std::unique_ptr<System> systemProto_;
  std::unique_ptr<SystemModel> model_;
};

TEST_F(SystemModelTest, CanEditMinLifetimeWhenLifetimeIsInfinite) {
  ASSERT_TRUE(model_->isInfiniteLifetime());

  QSignalSpy spy(model_.get(), &SystemModel::minLifetimeChanged);
  model_->setMinLifetime(15);

  EXPECT_EQ(15, model_->minLifetime());
  EXPECT_EQ(1, spy.size());
}

TEST_F(SystemModelTest, RejectsNegativeMinLifetime) {
  QSignalSpy spy(model_.get(), &SystemModel::minLifetimeChanged);
  model_->setMinLifetime(-1);

  EXPECT_EQ(0, model_->minLifetime());
  EXPECT_EQ(0, spy.size());
}

TEST_F(SystemModelTest, RejectsMinLifetimeGreaterThanMaxLifetimeWhenFinite) {
  model_->setMaxLifetime(30);
  ASSERT_EQ(30, model_->maxLifetime());

  QSignalSpy spy(model_.get(), &SystemModel::minLifetimeChanged);
  model_->setMinLifetime(35);

  EXPECT_EQ(0, model_->minLifetime());
  EXPECT_EQ(0, spy.size());

  model_->setMinLifetime(20);
  EXPECT_EQ(20, model_->minLifetime());
  EXPECT_EQ(1, spy.size());
}

TEST_F(SystemModelTest, RejectsMaxLifetimeLessThanOneUnlessInfinite) {
  model_->setMaxLifetime(20);
  ASSERT_EQ(20, model_->maxLifetime());

  QSignalSpy spy(model_.get(), &SystemModel::maxLifetimeChanged);
  model_->setMaxLifetime(0);
  EXPECT_EQ(20, model_->maxLifetime());
  EXPECT_EQ(0, spy.size());

  model_->setMaxLifetime(-5);
  EXPECT_EQ(20, model_->maxLifetime());
  EXPECT_EQ(0, spy.size());

  model_->setMaxLifetime(core::SystemParticle::INFINITE_LIFETIME);
  EXPECT_EQ(core::SystemParticle::INFINITE_LIFETIME, model_->maxLifetime());
  EXPECT_TRUE(model_->isInfiniteLifetime());
  EXPECT_EQ(1, spy.size());
}

TEST_F(SystemModelTest, ClampsMinLifetimeWhenMaxLifetimeReducedBelowMin) {
  model_->setMaxLifetime(50);
  model_->setMinLifetime(30);

  QSignalSpy minSpy(model_.get(), &SystemModel::minLifetimeChanged);
  QSignalSpy maxSpy(model_.get(), &SystemModel::maxLifetimeChanged);

  model_->setMaxLifetime(20);

  EXPECT_EQ(20, model_->maxLifetime());
  EXPECT_EQ(20, model_->minLifetime());
  EXPECT_EQ(1, maxSpy.size());
  EXPECT_EQ(1, minSpy.size());
}

TEST_F(SystemModelTest, TurningOffInfiniteLifetimeRestoresDefaultMaxLifetime) {
  ASSERT_TRUE(model_->isInfiniteLifetime());

  model_->setInfiniteLifetime(false);
  const int maxLifetime = model_->maxLifetime();

  EXPECT_FALSE(model_->isInfiniteLifetime());
  EXPECT_EQ(maxLifetime, kDefaultMaxLifetime);
  EXPECT_EQ(model_->defaultMaxLifetime(), kDefaultMaxLifetime);
}

TEST_F(SystemModelTest, SetProtoEmitsLifetimeChangedSignals) {
  auto next = std::make_unique<System>();
  next->set_min_lifetime(5);
  next->set_max_lifetime(kDefaultMaxLifetime);
  QSignalSpy minSpy(model_.get(), &SystemModel::minLifetimeChanged);
  QSignalSpy maxSpy(model_.get(), &SystemModel::maxLifetimeChanged);
  QSignalSpy infiniteSpy(model_.get(), &SystemModel::isInfiniteLifetimeChanged);

  model_->setProto(next.get());
  const int minLifetime = model_->minLifetime();
  const int maxLifetime = model_->maxLifetime();
  const bool infinite = model_->isInfiniteLifetime();

  EXPECT_EQ(minLifetime, 5);
  EXPECT_EQ(maxLifetime, kDefaultMaxLifetime);
  EXPECT_FALSE(infinite);
  EXPECT_EQ(minSpy.size(), 1);
  EXPECT_EQ(maxSpy.size(), 1);
  EXPECT_EQ(infiniteSpy.size(), 1);
}

TEST_F(SystemModelTest, AddBlendInitializesCanonicalBlendDefaults) {
  model_->addBlend();
  ASSERT_EQ(model_->blends()->size(), 1);
  BlendModel* blend = model_->blends()->at(0);

  EXPECT_FALSE(blend->isCamera());
  EXPECT_TRUE(blend->enabled());
  EXPECT_FLOAT_EQ(blend->weight(), 1.f);
  EXPECT_EQ(blend->coloringMethod()->typeIndex(), 1);
  EXPECT_FLOAT_EQ(blend->coloringMethod()->parameter(),
                  kDefaultSingleColorParam);
}

TEST_F(SystemModelTest, IsolatedBlendIndexDefaultsToMinusOne) {
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
}

TEST_F(SystemModelTest, SetIsolatedBlendIndexSetsValidIndexAndEmitsSignals) {
  model_->addBlend();
  model_->addBlend();
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->setIsolatedBlendIndex(1);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 1);
  ASSERT_TRUE(systemProto_->has_isolated_blend());
  EXPECT_EQ(systemProto_->isolated_blend().index(), 1u);
  EXPECT_EQ(isolatedSpy.size(), 1);
  EXPECT_EQ(protoSpy.size(), 1);
  EXPECT_EQ(visualSpy.size(), 1);
}

TEST_F(SystemModelTest, SetIsolatedBlendIndexIsNoOpWhenUnchanged) {
  model_->addBlend();
  model_->setIsolatedBlendIndex(0);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->setIsolatedBlendIndex(0);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 0);
  EXPECT_EQ(isolatedSpy.size(), 0);
  EXPECT_EQ(protoSpy.size(), 0);
  EXPECT_EQ(visualSpy.size(), 0);
}

TEST_F(SystemModelTest, SetIsolatedBlendIndexRejectsOutOfRangeValues) {
  model_->addBlend();
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->setIsolatedBlendIndex(-2);
  model_->setIsolatedBlendIndex(1);
  model_->setIsolatedBlendIndex(99);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(systemProto_->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 0);
  EXPECT_EQ(protoSpy.size(), 0);
  EXPECT_EQ(visualSpy.size(), 0);
}

TEST_F(SystemModelTest, ToggleIsolatedBlendIsolatesAndClears) {
  model_->addBlend();
  model_->addBlend();
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->toggleIsolatedBlend(1);
  const int afterFirstToggle = model_->isolatedBlendIndex();
  model_->toggleIsolatedBlend(1);
  const int afterSecondToggle = model_->isolatedBlendIndex();

  EXPECT_EQ(afterFirstToggle, 1);
  EXPECT_EQ(afterSecondToggle, -1);
  EXPECT_FALSE(systemProto_->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 2);
}

TEST_F(SystemModelTest, ToggleIsolatedBlendSwitchesDirectlyBetweenBlends) {
  model_->addBlend();
  model_->addBlend();
  model_->setIsolatedBlendIndex(0);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->toggleIsolatedBlend(1);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 1);
  ASSERT_TRUE(systemProto_->has_isolated_blend());
  EXPECT_EQ(systemProto_->isolated_blend().index(), 1u);
  EXPECT_EQ(isolatedSpy.size(), 1);
}

TEST_F(SystemModelTest, ToggleIsolatedBlendRejectsOutOfRangeIndices) {
  model_->addBlend();
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->toggleIsolatedBlend(-1);
  model_->toggleIsolatedBlend(1);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_EQ(isolatedSpy.size(), 0);
  EXPECT_EQ(protoSpy.size(), 0);
  EXPECT_EQ(visualSpy.size(), 0);
}

TEST_F(SystemModelTest, ClearIsolatedBlendClearsAndEmitsSignals) {
  model_->addBlend();
  model_->setIsolatedBlendIndex(0);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->clearIsolatedBlend();
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(systemProto_->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 1);
  EXPECT_EQ(protoSpy.size(), 1);
  EXPECT_EQ(visualSpy.size(), 1);
}

TEST_F(SystemModelTest, SoloingDisabledBlendDoesNotFlipEnabledFlag) {
  model_->addBlend();
  BlendModel* blend = model_->blends()->at(0);
  blend->setEnabled(false);
  ASSERT_FALSE(blend->enabled());

  model_->toggleIsolatedBlend(0);
  const int isolatedIndex = model_->isolatedBlendIndex();
  const bool enabledAfterSolo = blend->enabled();

  EXPECT_EQ(isolatedIndex, 0);
  EXPECT_FALSE(enabledAfterSolo);
}

TEST_F(SystemModelTest,
       SetProtoReportsMinusOneForOutOfRangeIsolatedBlendWithoutMutatingProto) {
  auto corrupted = std::make_unique<System>();
  corrupted->set_min_lifetime(0);
  corrupted->set_max_lifetime(30);
  initDefaultBlend(corrupted->add_blends());
  corrupted->mutable_isolated_blend()->set_index(5);

  model_->setProto(corrupted.get());
  const int isolatedIndex = model_->isolatedBlendIndex();
  std::vector<std::string> warnings;
  toCameraSystem(*model_->proto(), &warnings);

  EXPECT_EQ(isolatedIndex, -1);
  ASSERT_TRUE(corrupted->has_isolated_blend());
  EXPECT_EQ(corrupted->isolated_blend().index(), 5u);
  EXPECT_THAT(warnings, ElementsAre("Isolated blend index 5 is out of range"));
}

TEST_F(SystemModelTest,
       SetProtoEmitsIsolatedBlendIndexChangedWhenEffectiveChanges) {
  auto first = std::make_unique<System>();
  initDefaultBlend(first->add_blends());
  initDefaultBlend(first->add_blends());
  first->mutable_isolated_blend()->set_index(1);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->setProto(first.get());
  const int afterFirstLoad = model_->isolatedBlendIndex();
  auto second = std::make_unique<System>();
  initDefaultBlend(second->add_blends());
  model_->setProto(second.get());
  const int afterSecondLoad = model_->isolatedBlendIndex();

  EXPECT_EQ(afterFirstLoad, 1);
  EXPECT_EQ(afterSecondLoad, -1);
  EXPECT_EQ(isolatedSpy.size(), 2);
}

TEST_F(SystemModelTest, ClearIsolatedBlendCleansUpOutOfRangeLoadedProto) {
  auto corrupted = std::make_unique<System>();
  initDefaultBlend(corrupted->add_blends());
  corrupted->mutable_isolated_blend()->set_index(5);
  model_->setProto(corrupted.get());
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);
  QSignalSpy protoSpy(model_.get(), &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(model_.get(), &SystemModel::visuallyChanged);

  model_->clearIsolatedBlend();
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(corrupted->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 0);
  EXPECT_EQ(protoSpy.size(), 1);
  EXPECT_EQ(visualSpy.size(), 1);
}

TEST_F(SystemModelTest, AddBlendPreservesActiveIsolatedBlend) {
  model_->addBlend();
  model_->addBlend();
  model_->setIsolatedBlendIndex(1);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->addBlend();
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 1);
  EXPECT_EQ(isolatedSpy.size(), 0);
}

TEST_F(SystemModelTest, AddBlendCleansUpOutOfRangeIsolatedBlend) {
  auto corrupted = std::make_unique<System>();
  initDefaultBlend(corrupted->add_blends());
  corrupted->mutable_isolated_blend()->set_index(1);
  model_->setProto(corrupted.get());
  ASSERT_EQ(model_->isolatedBlendIndex(), -1);

  model_->addBlend();
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(corrupted->has_isolated_blend());
}

TEST_F(SystemModelTest, DeleteBlendBeforeIsolatedDecrementsIsolatedIndex) {
  model_->addBlend();
  model_->addBlend();
  model_->addBlend();
  model_->blends()->at(2)->setName(QStringLiteral("Target"));
  model_->setIsolatedBlendIndex(2);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->deleteBlendAt(0);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 1);
  ASSERT_TRUE(systemProto_->has_isolated_blend());
  EXPECT_EQ(systemProto_->isolated_blend().index(), 1u);
  EXPECT_EQ(model_->blends()->at(1)->name(), QStringLiteral("Target"));
  EXPECT_EQ(isolatedSpy.size(), 1);
}

TEST_F(SystemModelTest, DeleteIsolatedBlendClearsIsolation) {
  model_->addBlend();
  model_->addBlend();
  model_->setIsolatedBlendIndex(1);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->deleteBlendAt(1);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(systemProto_->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 1);
}

TEST_F(SystemModelTest, DeleteOnlyBlendWhenIsolatedClearsIsolation) {
  model_->addBlend();
  model_->setIsolatedBlendIndex(0);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->deleteBlendAt(0);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_EQ(model_->blends()->size(), 0);
  EXPECT_FALSE(systemProto_->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 1);
}

TEST_F(SystemModelTest, DeleteBlendAfterIsolatedLeavesIsolationUnchanged) {
  model_->addBlend();
  model_->addBlend();
  model_->addBlend();
  model_->setIsolatedBlendIndex(0);
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->deleteBlendAt(2);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, 0);
  ASSERT_TRUE(systemProto_->has_isolated_blend());
  EXPECT_EQ(systemProto_->isolated_blend().index(), 0u);
  EXPECT_EQ(isolatedSpy.size(), 0);
}

TEST_F(SystemModelTest, DeleteBlendCleansUpOutOfRangeIsolatedBlend) {
  auto corrupted = std::make_unique<System>();
  initDefaultBlend(corrupted->add_blends());
  initDefaultBlend(corrupted->add_blends());
  corrupted->mutable_isolated_blend()->set_index(7);
  model_->setProto(corrupted.get());
  QSignalSpy isolatedSpy(model_.get(), &SystemModel::isolatedBlendIndexChanged);

  model_->deleteBlendAt(0);
  const int isolatedIndex = model_->isolatedBlendIndex();

  EXPECT_EQ(isolatedIndex, -1);
  EXPECT_FALSE(corrupted->has_isolated_blend());
  EXPECT_EQ(isolatedSpy.size(), 0);
}

}  // namespace chaoskit::ui
