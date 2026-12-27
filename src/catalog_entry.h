#pragma once

// Standard sha256sum format. Each top-level folder is a project and
// each BIN in it is a version. No repo-specific JSON or GitHub token.
struct CatalogEntry {
    String digest, path, project, leaf;

    bool next(const String &index, unsigned &pos) {
        while (pos < index.length()) {
            int end = index.indexOf('\n', pos);
            if (end < 0) end = index.length();
            unsigned start = pos;
            pos = end + 1;
            if (end - start <= 70 || index[start+64] != ' ' || index[start+65] != ' ') continue;
            path = index.substring(start + 66, end);
            path.trim();
            int slash = path.indexOf('/');
            if (slash < 1 || path.indexOf('\\') >= 0 || path.indexOf("../") >= 0 ||
                path.indexOf("//") >= 0 || !path.endsWith(".bin")) continue;
            digest = index.substring(start, start + 64);
            digest.toLowerCase();
            if (strspn(digest.c_str(), "0123456789abcdef") != 64) continue;
            project = path.substring(0, slash);
            leaf = path.substring(path.lastIndexOf('/') + 1);
            return true;
        }
        return false;
    }

    int launcherVersion() const {
        if (project != "MaterialLauncher") return 0;
        int n = path.substring(18).toInt();
        return n > 0 && path == "MaterialLauncher/v" + String(n) + "/MateralLauncherDev-v" + String(n) + ".bin" ? n : 0;
    }
};
