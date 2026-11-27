/* CodeOS implementation of the two QStandardPaths methods Qt needs.
 *
 * The upstream Unix implementation lives in qstandardpaths_unix.cpp, which
 * CMake skips for a custom CMAKE_SYSTEM_NAME.  Without these definitions the
 * QtCore archive has unresolved `standardLocations`/`writableLocation`
 * references from QSettings and QFileDialog.  Keep the answers simple: the
 * CodeOS view has a single user and a writable /tmp volume.
 */
#include <QtCore/QStandardPaths>

QString QStandardPaths::writableLocation(QStandardPaths::StandardLocation type)
{
    switch (type) {
    case DesktopLocation:
        return QStringLiteral("/root/Desktop");
    case DocumentsLocation:
        return QStringLiteral("/root/Documents");
    case DownloadLocation:
        return QStringLiteral("/root/Downloads");
    case MusicLocation:
        return QStringLiteral("/root/Music");
    case MoviesLocation:
        return QStringLiteral("/root/Videos");
    case PicturesLocation:
        return QStringLiteral("/root/Pictures");
    case HomeLocation:
        return QStringLiteral("/root");
    case TempLocation:
    case CacheLocation:
    case GenericCacheLocation:
    case AppLocalDataLocation:
    case AppDataLocation:
    case ConfigLocation:
    case AppConfigLocation:
    case GenericConfigLocation:
    case RuntimeLocation:
    case StateLocation:
    case GenericStateLocation:
        return QStringLiteral("/tmp");
    case FontsLocation:
        return QStringLiteral("/usr/share/fonts");
    case ApplicationsLocation:
        return QStringLiteral("/bin");
    case GenericDataLocation:
    case PublicShareLocation:
    case TemplatesLocation:
        return QStringLiteral("/usr/share");
    }
    return QStringLiteral("/");
}

QStringList QStandardPaths::standardLocations(QStandardPaths::StandardLocation type)
{
    QStringList paths;
    paths.append(writableLocation(type));
    if (type == GenericDataLocation || type == AppDataLocation
        || type == AppLocalDataLocation || type == PublicShareLocation)
        paths.append(QStringLiteral("/usr/share"));
    return paths;
}
