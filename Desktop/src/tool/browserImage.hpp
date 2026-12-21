#pragma once
#include "tool/toolContext.hpp"
#include <QCoreApplication>
#include <QPointer>
#include <QTemporaryFile>
namespace lyra::desktop {
inline void importBrowserImage(const QByteArray &png, ResourceManager store,
                               QPointer<AgentNotifications> owner,
                               std::function<bool()> allowed,
                               ToolOutputCallback output) {
  auto file = std::make_shared<QTemporaryFile>();
  if (!file->open() || file->write(png) != png.size() || !file->flush())
    throw std::runtime_error("Cannot stage screenshot");
  file->close();
  using lyra::types::resource;
  const resource image(file->fileName().toStdString(),
                       resource::Metadata{"screenshot.png", "image/png"});
  store.importResource(image).then(
      QCoreApplication::instance(),
      [file, store, owner, allowed, output](QFuture<QUuid> future) {
        ToolResult reply;
        QUuid id;
        try {
          id = future.result();
          if (!owner || !allowed())
            throw std::runtime_error("Page access revoked");
          reply.content.push_back({ResourceInput{
              std::make_shared<const resource>(store.getResource(id))}});
          // The Agent's history needs the import reference until teardown.
          // Saved snapshots retain their own references.
          QObject::connect(owner.data(), &QObject::destroyed, [store, id] {
            releaseResourceReferences(store, {id});
          });
        } catch (const std::exception &error) {
          if (!id.isNull())
            releaseResourceReferences(store, {id});
          reply = {.content = {{std::string(error.what())}}, .isError = true};
        } catch (...) {
          if (!id.isNull())
            releaseResourceReferences(store, {id});
          reply = {.content = {{std::string("Screenshot import failed")}},
                   .isError = true};
        }
        output(std::move(reply));
      });
}

} // namespace lyra::desktop
