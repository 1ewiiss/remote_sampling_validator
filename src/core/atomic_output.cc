#include "atomic_output.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QUuid>

namespace sampling {

QStringList ShapefilePaths(const QString& path) {
    const QFileInfo info(path);
    const QString base = info.dir().absoluteFilePath(info.completeBaseName());
    QStringList paths;
    for (const auto* suffix : {".shp", ".shx", ".dbf", ".prj", ".cpg", ".qix",
                               ".sbn", ".sbx", ".shp.xml", ".qpj", ".fix"}) {
        paths.append(base + suffix);
    }
    return paths;
}

namespace {

QString UniqueBase(const QFileInfo& final_info, const QString& role) {
    const QString token = QUuid::createUuid().toString(QUuid::Id128);
    return final_info.dir().filePath(
        "." + final_info.completeBaseName() + "." + token + "." + role);
}

QString PathWithExtension(const QString& base, const QString& extension) {
    return base + "." + extension;
}

QString BasePath(const QString& path) {
    const QFileInfo info(path);
    return info.dir().filePath(info.completeBaseName());
}

QStringList DatasetMembers(const QString& path) {
    QStringList paths;
    for (const auto& member : ShapefilePaths(path)) {
        if (QFileInfo(member).isFile()) paths.append(member);
    }
    return paths;
}

void RemoveMembers(const QString& path) {
    for (const QString& member : DatasetMembers(path)) {
        QFile::remove(member);
    }
}

OperationResult CommitSingleFile(
    const QString& temporary_path,
    const QString& final_path) {
    const QFileInfo temporary(temporary_path);
    if (!temporary.exists() || !temporary.isFile()) {
        return OperationResult::Fail("Atomic temporary output does not exist");
    }

    const QFileInfo final_info(final_path);
    const QString backup_path = UniqueBase(final_info, "backup")
                                + (final_info.suffix().isEmpty()
                                       ? QString()
                                       : "." + final_info.suffix());
    const bool had_final = final_info.exists();
    if (had_final && !QFile::rename(final_path, backup_path)) {
        return OperationResult::Fail(
            "Cannot back up existing output before commit");
    }

    if (!QFile::rename(temporary_path, final_path)) {
        if (had_final && !QFile::rename(backup_path, final_path)) {
            return OperationResult::Fail(
                "Atomic commit failed and the destination backup could not be restored");
        }
        return OperationResult::Fail("Cannot publish atomic output");
    }

    // Publication is durable; backup cleanup is best effort from this point.
    if (had_final) {
        QFile::remove(backup_path);
    }
    return OperationResult::Ok();
}

OperationResult ValidateShapefileSet(const QString& temporary_path) {
    static const QStringList kRequiredExtensions = {
        "shp", "shx", "dbf", "prj",
    };
    const QString base = BasePath(temporary_path);
    for (const QString& extension : kRequiredExtensions) {
        const QFileInfo member(PathWithExtension(base, extension));
        if (!member.exists() || !member.isFile()) {
            return OperationResult::Fail(
                "Shapefile output is missing required ." + extension
                + " member");
        }
    }
    return OperationResult::Ok();
}

OperationResult CommitShapefileSet(
    const QString& temporary_path,
    const QString& final_path) {
    const OperationResult validation = ValidateShapefileSet(temporary_path);
    if (!validation.ok) {
        return validation;
    }

    const QFileInfo final_info(final_path);
    const QString final_base = QFileInfo(BasePath(final_path)).absoluteFilePath();
    const QString backup_base = UniqueBase(final_info, "backup");
    const QStringList existing_members = DatasetMembers(final_path);
    const QStringList temporary_members = DatasetMembers(temporary_path);

    QStringList backed_up_extensions;
    for (const QString& member : existing_members) {
        const QString extension = member.mid(final_base.size() + 1);
        if (!QFile::rename(member, PathWithExtension(backup_base, extension))) {
            for (const QString& restored_extension : backed_up_extensions) {
                QFile::rename(
                    PathWithExtension(backup_base, restored_extension),
                    PathWithExtension(final_base, restored_extension));
            }
            return OperationResult::Fail(
                "Cannot back up the existing Shapefile set");
        }
        backed_up_extensions.push_back(extension);
    }

    QStringList published_extensions;
    const QString temporary_base = QFileInfo(BasePath(temporary_path)).absoluteFilePath();
    for (const QString& member : temporary_members) {
        const QString extension = member.mid(temporary_base.size() + 1);
        if (!QFile::rename(member, PathWithExtension(final_base, extension))) {
            for (const QString& published_extension : published_extensions) {
                QFile::remove(PathWithExtension(final_base, published_extension));
            }
            bool restored = true;
            for (const QString& backup_extension : backed_up_extensions) {
                restored = QFile::rename(
                               PathWithExtension(backup_base, backup_extension),
                               PathWithExtension(final_base, backup_extension))
                           && restored;
            }
            if (!restored) {
                return OperationResult::Fail(
                    "Shapefile commit failed and its backup could not be fully restored");
            }
            return OperationResult::Fail("Cannot publish the Shapefile set");
        }
        published_extensions.push_back(extension);
    }

    // Every temporary member is now published, so cleanup cannot undo commit.
    for (const QString& extension : backed_up_extensions) {
        QFile::remove(PathWithExtension(backup_base, extension));
    }
    return OperationResult::Ok();
}

}  // namespace

AtomicOutput::~AtomicOutput() {
    Cancel();
}

OperationResult AtomicOutput::Create(
    const QString& final_path,
    bool shapefile_set,
    AtomicOutput* output) {
    if (output == nullptr) {
        return OperationResult::Fail("Atomic output is null");
    }
    output->Cancel();
    if (final_path.isEmpty()) {
        return OperationResult::Fail("Atomic final path is empty");
    }

    const QFileInfo final_info(final_path);
    const QFileInfo parent_info(final_info.absolutePath());
    if (!parent_info.exists() || !parent_info.isDir()) {
        return OperationResult::Fail(
            "Atomic output directory does not exist: "
            + final_info.absolutePath());
    }
    if (shapefile_set
        && final_info.suffix().compare("shp", Qt::CaseInsensitive) != 0) {
        return OperationResult::Fail(
            "Shapefile atomic output must use a .shp path");
    }

    const QString temporary_base = UniqueBase(final_info, "temporary");
    output->final_path_ = final_info.absoluteFilePath();
    output->temporary_path_ = temporary_base
                              + (final_info.suffix().isEmpty()
                                     ? QString()
                                     : "." + final_info.suffix());
    output->shapefile_set_ = shapefile_set;
    output->active_ = true;
    return OperationResult::Ok();
}

QString AtomicOutput::temporary_path() const {
    return temporary_path_;
}

OperationResult AtomicOutput::Commit() {
    if (!active_) {
        return OperationResult::Fail("Atomic output is not active");
    }
    const OperationResult result = shapefile_set_
                                       ? CommitShapefileSet(
                                             temporary_path_, final_path_)
                                       : CommitSingleFile(
                                             temporary_path_, final_path_);
    if (result.ok) {
        active_ = false;
    }
    return result;
}

void AtomicOutput::Cancel() {
    if (active_) {
        if (shapefile_set_) {
            RemoveMembers(temporary_path_);
        } else if (QFileInfo::exists(temporary_path_)) {
            QFile::remove(temporary_path_);
        }
    }
    active_ = false;
}

}  // namespace sampling
