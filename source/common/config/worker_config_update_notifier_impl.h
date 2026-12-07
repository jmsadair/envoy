#pragma once

#include <list>
#include <map>
#include <memory>
#include <string>

#include "envoy/config/worker_config_update_notifier.h"
#include "envoy/singleton/instance.h"
#include "envoy/singleton/manager.h"

#include "source/common/common/assert.h"

namespace Envoy {
namespace Config {

class WorkerConfigUpdateNotifierImpl;
using WorkerConfigUpdateNotifierImplSharedPtr = std::shared_ptr<WorkerConfigUpdateNotifierImpl>;

/**
 * Server-wide WorkerConfigUpdateNotifier. It is pinned in the singleton manager, so that callbacks
 * stay registered even if no one holds the returned pointer.
 *
 * Subsystems that install resources on the workers register each resource as a Source, so that
 * callbacks that are added after the resource has been installed on every worker are invoked with
 * it right away, and call notify() whenever a new version has been installed on every worker.
 */
class WorkerConfigUpdateNotifierImpl : public WorkerConfigUpdateNotifier,
                                       public Singleton::Instance {
public:
  /**
   * A resource that is installed on the workers.
   */
  class Source {
  public:
    virtual ~Source() = default;

    /**
     * Invokes the callback with the resource if its latest version has been installed on every
     * worker, and does nothing otherwise.
     * The callback runs synchronously and may unregister and destroy this source.
     */
    virtual void reportInstalled(const Callback& callback) const PURE;
  };

  /**
   * @return the server-wide notifier, creating it if needed. Main thread only.
   */
  static WorkerConfigUpdateNotifierImplSharedPtr get(Singleton::Manager& singleton_manager);

  // Config::WorkerConfigUpdateNotifier
  Common::CallbackHandlePtr addCallback(absl::string_view resource_type,
                                        absl::string_view resource_name,
                                        Callback callback) override;

  using WorkerConfigUpdateNotifier::addCallback;

  /**
   * Registers a resource that is installed on the workers. The source must outlive the returned
   * handle, which unregisters it when destroyed. It may unregister during callback delivery.
   * Main thread only.
   */
  Common::CallbackHandlePtr addSource(absl::string_view resource_type,
                                      absl::string_view resource_name, const Source& source);

  /**
   * Invokes the callbacks that watch the updated resource. Main thread only.
   */
  void notify(const WorkerConfigUpdate& update);

private:
  struct SourceEntry {
    const Source* source_;
  };
  struct CallbackEntry {
    Callback callback_;
    bool active_{true};
  };
  using Key = std::pair<std::string, std::string>;
  struct Registry {
    std::map<Key, std::list<std::shared_ptr<SourceEntry>>> sources_;
    std::map<Key, std::list<std::shared_ptr<CallbackEntry>>> callbacks_;
    uint32_t delivery_depth_{0};
  };
  const std::shared_ptr<Registry> registry_{std::make_shared<Registry>()};
};

} // namespace Config
} // namespace Envoy
