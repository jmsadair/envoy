#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include "envoy/common/callback.h"
#include "envoy/common/pure.h"
#include "envoy/singleton/manager.h"

#include "source/common/common/assert.h"
#include "source/common/config/resource_name.h"
#include "source/common/protobuf/protobuf.h"

#include "absl/strings/string_view.h"

namespace Envoy {
namespace Config {

/**
 * An xDS resource that has been installed on the main thread and on every worker thread. All
 * references are only valid for the duration of the callback that receives it.
 */
struct WorkerConfigUpdate {
  // The resource type, without a type URL prefix, e.g. "envoy.config.route.v3.RouteConfiguration".
  absl::string_view resource_type_;
  // The name of the resource.
  absl::string_view resource_name_;
  // The xDS version that supplied the resource.
  absl::string_view version_;
  // The installed resource.
  const Protobuf::Any& resource_;
  // A hash of the installed resource, as computed by the subsystem that installed it. It is only
  // meaningful for comparing versions of the same resource.
  uint64_t hash_;
};

/**
 * Notifies subscribers once an xDS resource has been installed on every worker thread, after which
 * new work on any worker uses it.
 *
 * Only the latest version of a resource is notified: a version that is superseded by a newer one
 * before every worker has installed it is skipped, since the newer one is notified once it has been
 * installed in turn. Versions that are never installed, e.g. because they are rejected or don't
 * change the resource, aren't notified either.
 *
 * Callbacks are invoked on the main thread. Callbacks must be added, and their handles destroyed,
 * on the main thread as well.
 */
class WorkerConfigUpdateNotifier {
public:
  using Callback = std::function<void(const WorkerConfigUpdate&)>;

  virtual ~WorkerConfigUpdateNotifier() = default;

  /** @return the server-wide notifier, creating it if needed. Main thread only. */
  static std::shared_ptr<WorkerConfigUpdateNotifier> get(Singleton::Manager& singleton_manager);

  /**
   * Adds a callback that is invoked whenever a new version of the given resource has been
   * installed on every worker. If the latest version of the resource has already been installed on
   * every worker, the callback is also invoked with it before this returns, so that subscribers
   * that are added late don't have to wait for the next version.
   * Subscriptions made during callback delivery receive future updates only; they do not catch up
   * or participate in the current delivery. Destroying a handle cancels any remaining delivery to
   * it. Distinct config sources with the same type and name fan out to the same subscribers. A late
   * subscriber can receive multiple catch-up calls, one per installed source.
   * @param resource_type supplies the type of the resource to watch, without a type URL prefix.
   * @param resource_name supplies the name of the resource to watch.
   * @param callback supplies the callback.
   * @return a handle that removes the callback when destroyed.
   */
  virtual Common::CallbackHandlePtr addCallback(absl::string_view resource_type,
                                                absl::string_view resource_name,
                                                Callback callback) PURE;

  template <class Proto>
  using TypedCallback =
      std::function<void(const Proto& resource, const WorkerConfigUpdate& update)>;

  /** Like addCallback(), with the installed resource unpacked into the given proto type. */
  template <class Proto>
  Common::CallbackHandlePtr addCallback(absl::string_view resource_name,
                                        TypedCallback<Proto> callback) {
    return addCallback(getResourceName<Proto>(), resource_name,
                       [callback = std::move(callback)](const WorkerConfigUpdate& update) {
                         Proto resource;
                         if (!update.resource_.UnpackTo(&resource)) {
                           IS_ENVOY_BUG("worker config update doesn't match its resource type");
                           return;
                         }
                         callback(resource, update);
                       });
  }
};

} // namespace Config
} // namespace Envoy
