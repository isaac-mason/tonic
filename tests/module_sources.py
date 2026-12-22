import json
import os
import sys

manifest, name = sys.argv[1:]
root = os.path.dirname(manifest)
with open(manifest, encoding="utf-8") as file:
    modules = {module["logical-name"]: module for module in json.load(file)["modules"]}
module = modules[name]
print(os.path.normpath(os.path.join(root, module["source-path"])))
for directory in module["local-arguments"]["system-include-directories"]:
    print("-isystem" + os.path.normpath(os.path.join(root, directory)))
