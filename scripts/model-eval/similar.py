"""Prints the "similar notes" the running app shows for every note (port in argv[1])."""
import json
import sys
import urllib.request

base = f"http://localhost:{sys.argv[1]}/api"
for n in json.load(urllib.request.urlopen(f"{base}/notes")):
    sim = json.load(urllib.request.urlopen(f"{base}/notes/{n['id']}/similar"))
    print(f"{n['title']:24s} → " + ", ".join(f"{s['title']} {round(s.get('score', 0) * 100)}%" for s in sim))
