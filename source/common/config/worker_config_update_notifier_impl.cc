#include "source/common/config/worker_config_update_notifier_impl.h"

#include <vector>

#include "source/common/common/assert.h"

namespace Envoy {
namespace Config {

SINGLETON_MANAGER_REGISTRATION(worker_config_update_notifier);

std::shared_ptr<WorkerConfigUpdateNotifier>
WorkerConfigUpdateNotifier::get(Singleton::Manager& singleton_manager) {
  return WorkerConfigUpdateNotifierImpl::get(singleton_manager);
}

namespace {

class RegistrationHandle : public Common::CallbackHandle {
public:
  explicit RegistrationHandle(std::function<void()> cancel) : cancel_(std::move(cancel)) {}
  ~RegistrationHandle() override {
    ASSERT_IS_MAIN_OR_TEST_THREAD();
    cancel_();
  }

private:
  const std::function<void()> cancel_;
};

class DeliveryScope {
public:
  explicit DeliveryScope(uint32_t& depth) : depth_(depth) { ++depth_; }
  ~DeliveryScope() { --depth_; }

private:
  uint32_t& depth_;
};

// Callbacks may destroy the subscription that owns the original resource and strings.
class OwnedUpdate {
public:
  explicit OwnedUpdate(const WorkerConfigUpdate& update)
      : type_(update.resource_type_), name_(update.resource_name_), version_(update.version_),
        resource_(update.resource_), update_{type_, name_, version_, resource_, update.hash_} {}

  const std::string type_;
  const std::string name_;
  const std::string version_;
  const Protobuf::Any resource_;
  const WorkerConfigUpdate update_;
};

} // namespace

WorkerConfigUpdateNotifierImplSharedPtr
WorkerConfigUpdateNotifierImpl::get(Singleton::Manager& singleton_manager) {
  return singleton_manager.getTyped<WorkerConfigUpdateNotifierImpl>(
      SINGLETON_MANAGER_REGISTERED_NAME(worker_config_update_notifier),
      [] { return std::make_shared<WorkerConfigUpdateNotifierImpl>(); }, /*pin=*/true);
}

Common::CallbackHandlePtr
WorkerConfigUpdateNotifierImpl::addCallback(absl::string_view resource_type,
                                            absl::string_view resource_name, Callback callback) {
  ASSERT_IS_MAIN_OR_TEST_THREAD();
  const auto registry = registry_;
  const Key key{std::string(resource_type), std::string(resource_name)};
  auto entry = std::make_shared<CallbackEntry>(CallbackEntry{std::move(callback)});
  auto& callbacks = registry->callbacks_[key];
  const auto position = callbacks.insert(callbacks.end(), entry);
  auto handle = std::make_unique<RegistrationHandle>([registry, key, position, entry]() {
    entry->active_ = false;
    auto bucket = registry->callbacks_.find(key);
    bucket->second.erase(position);
    if (bucket->second.empty()) {
      registry->callbacks_.erase(bucket);
    }
  });
  if (registry->delivery_depth_ == 0) {
    DeliveryScope delivery(registry->delivery_depth_);
    const auto bucket = registry->sources_.find(key);
    if (bucket != registry->sources_.end()) {
      const std::vector<std::shared_ptr<SourceEntry>> sources(bucket->second.begin(),
                                                              bucket->second.end());
      for (const auto& source : sources) {
        if (source->source_ != nullptr && entry->active_) {
          source->source_->reportInstalled([entry](const WorkerConfigUpdate& update) {
            const OwnedUpdate owned(update);
            if (entry->active_) {
              entry->callback_(owned.update_);
            }
          });
        }
      }
    }
  }
  return handle;
}

Common::CallbackHandlePtr WorkerConfigUpdateNotifierImpl::addSource(absl::string_view resource_type,
                                                                    absl::string_view resource_name,
                                                                    const Source& source) {
  ASSERT_IS_MAIN_OR_TEST_THREAD();
  const auto registry = registry_;
  const Key key{std::string(resource_type), std::string(resource_name)};
  auto entry = std::make_shared<SourceEntry>(SourceEntry{&source});
  auto& sources = registry->sources_[key];
  const auto position = sources.insert(sources.end(), entry);
  return std::make_unique<RegistrationHandle>([registry, key, position, entry]() {
    entry->source_ = nullptr;
    auto bucket = registry->sources_.find(key);
    bucket->second.erase(position);
    if (bucket->second.empty()) {
      registry->sources_.erase(bucket);
    }
  });
}

void WorkerConfigUpdateNotifierImpl::notify(const WorkerConfigUpdate& update) {
  ASSERT_IS_MAIN_OR_TEST_THREAD();
  const auto registry = registry_;
  const auto bucket = registry->callbacks_.find(
      {std::string(update.resource_type_), std::string(update.resource_name_)});
  if (bucket == registry->callbacks_.end()) {
    return;
  }
  const OwnedUpdate owned(update);
  const std::vector<std::shared_ptr<CallbackEntry>> callbacks(bucket->second.begin(),
                                                              bucket->second.end());
  DeliveryScope delivery(registry->delivery_depth_);
  for (const auto& entry : callbacks) {
    if (entry->active_) {
      entry->callback_(owned.update_);
    }
  }
}

} // namespace Config
} // namespace Envoy
