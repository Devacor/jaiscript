#!/usr/bin/env python3
"""fuzz_rediscover.py: how many of the zoo's defects the generator finds again on saved runners ("rediscovers k of n").

  python tools/ci/fuzz_rediscover.py --fuzz build-rel/bin/jaiscript_fuzz.exe --runners runners.json --score v060,main21n,b24
      [--seeds 1..5000] [--flags "--max-depth 3"] [--zoo source/tests/fuzz/zoo] [--work DIR] [--jobs 2]

runners.json lists saved runners (jaiscript.exe) oldest first: [{"name": "v060", "path": ".../jaiscript.exe"}, ...]. For each scored
runner R:
  n  the zoo's defects that show on R: rows whose interpreter, vm and vm-reference outputs differ there (rows a group line in
     zoo/groups.txt joins count once);
  k  those the generator finds again: jaiscript_fuzz --emit writes the seeds' segments, each runs on R's three backends, and a
     divergent program is matched to a zoo defect when both have the same fix window (the first later runner on which they agree,
     or none: still open) and the same kind (the odd side, trace lines only or not; for a program that checks itself, each rule every
     side reports broken, `ZR-VIOLATION [rule]`, is a kind of its own, fixed on the first runner where no side reports it). A window
     with several zoo defects of the kind
     credits each of them in the upper count and none in the exact count.
A divergence open on the newest runner that matches no open zoo row is printed as a lead (a new defect, or a known one the zoo
lacks). Budget, timeouts, call depth and native stack exhaustion are skips: the runner leaves the backends' depth caps apart.
The last line: REDISCOVER DONE.
"""
import argparse, concurrent.futures, glob, json, os, re, shutil, subprocess, sys, tempfile

SKIP = ('budget exceeded', 'call depth', 'maximum recursion', 'stack overflow', 'memory cap', 'recursion depth', 'nesting too deep',
	'native stack exhausted')
BACKENDS = ('interp', 'vm', 'vm-reference')
TRACE = re.compile(r'^\s*at .*\(.*:\d+\)\s*$')
RULE = re.compile(r'ZR-VIOLATION \[([^\]]+)\]')


def run(exe, path, backend):
	# every run compiles the source: a bite another backend or runner left in .cache would load instead, compiled otherwise
	shutil.rmtree(os.path.join(os.path.dirname(path), '.cache'), ignore_errors=True)
	try:
		r = subprocess.run([exe, f'--backend={backend}', '--budget=1', path], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
			stdin=subprocess.DEVNULL, timeout=20)
		return r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n') + f'[exit {r.returncode}]'
	except subprocess.TimeoutExpired:
		return None


def verdict(exe, path):
	"""('agree' | 'skip' | 'diverge', kinds): '<odd side>[ trace]' where the outputs differ, and 'self [<rule>]' for each rule every
	side reports broken"""
	outs = {}
	for b in BACKENDS:
		t = run(exe, path, b)
		if t is None or any(s in t.lower() for s in SKIP):
			return 'skip', []
		outs[b] = t.replace(os.path.abspath(path), 'F')
	rules = set.intersection(*(set(RULE.findall(t)) for t in outs.values()))
	kinds = [f'self [{r}]' for r in sorted(rules)]
	if len(set(outs.values())) == 1:
		return ('diverge', kinds) if kinds else ('agree', [])
	strip = lambda t: '\n'.join(l for l in t.splitlines() if not TRACE.match(l))
	trace = len({strip(t) for t in outs.values()}) == 1
	i, v, r = outs['interp'], outs['vm'], outs['vm-reference']
	odd = 'vm-ref' if i == v else 'vm' if i == r else 'interp' if v == r else 'all'
	return 'diverge', [odd + (' trace' if trace else '')] + kinds


def copy_private(src, work, zoo_row=False):
	"""a private copy: the runner writes .cache/ beside its script, and run() clears it before each run"""
	dst = os.path.join(work, os.path.basename(src))
	text = open(src, encoding='utf-8').read()
	# a reload row writes its module beside itself, where the harness gives it a directory of its own
	text = text.replace('"@ZRDIR@"', 'current_script_dir() + "/"')
	# the harness runs a zoo row in a warn region opened on its first line (an emitted segment carries its own)
	open(dst, 'w', encoding='utf-8', newline='').write(('[[warn_mode]]; ' if zoo_row else '') + text)
	return dst


def window(runners, start, path, work, kind, zoo_row=False):
	"""the first runner after `start` (index) on which the program no longer shows `kind`, or None: a rule once no side reports
	it, an odd side once the backends agree"""
	copy = copy_private(path, work, zoo_row)
	for name, exe in runners[start + 1:]:
		v, kinds = verdict(exe, copy)
		if v == 'skip':
			continue
		if kind.startswith('self ') and kind not in kinds:
			return name
		if not kind.startswith('self ') and not any(not k.startswith('self ') for k in kinds):
			return name
	return None


def groups_of(zoo_dir):
	group = {}
	path = os.path.join(zoo_dir, 'groups.txt')
	if os.path.exists(path):
		for line in open(path, encoding='utf-8'):
			ids = line.split('#')[0].split()
			for i in ids:
				group[i] = ids[0]
	return group


def parallel(jobs, fn, items):
	with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
		return list(pool.map(fn, items))


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument('--fuzz', required=True)
	ap.add_argument('--runners', required=True)
	ap.add_argument('--score', required=True)
	ap.add_argument('--seeds', default='1..5000')
	ap.add_argument('--flags', default='--max-depth 3')
	ap.add_argument('--zoo', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'source', 'tests', 'fuzz', 'zoo'))
	ap.add_argument('--work', default=None)
	ap.add_argument('--jobs', type=int, default=2)
	a = ap.parse_args()
	runners = [(r['name'], r['path']) for r in json.load(open(a.runners, encoding='utf-8'))]
	names = [n for n, _ in runners]
	work = a.work or tempfile.mkdtemp(prefix='rediscover_')
	os.makedirs(work, exist_ok=True)
	first, last = map(int, a.seeds.split('..'))
	emit = os.path.join(work, 'emit')
	if not os.path.isdir(emit):
		subprocess.run([a.fuzz, '--emit', emit, '--seed-start', str(first), '--iterations', str(last - first + 1)] + a.flags.split(), check=True,
			stdout=subprocess.DEVNULL)
	files = sorted(glob.glob(os.path.join(emit, '*.jai')))
	zoo_rows = sorted(glob.glob(os.path.join(a.zoo, '*.jai')))
	group = groups_of(a.zoo)
	zid = lambda path: group.get(os.path.basename(path).split('_')[0], os.path.basename(path).split('_')[0])
	print(f'{len(files)} generated files (seeds {a.seeds}, {a.flags}), {len(zoo_rows)} zoo rows, runners {", ".join(names)}', flush=True)

	for target in a.score.split(','):
		at = names.index(target)
		exe = runners[at][1]
		rwork = os.path.join(work, target)
		os.makedirs(rwork, exist_ok=True)
		# the zoo on the target: each showing defect with its kind and fix window
		def zoo_one(path):
			sub = tempfile.mkdtemp(dir=rwork)
			v, kinds = verdict(exe, copy_private(path, sub, True))
			# a row that checks itself is the defect its rule names
			kind = next((k for k in kinds if k.startswith('self ')), kinds[0] if kinds else '')
			return (path, v, kind, window(runners, at, path, sub, kind, True) if v == 'diverge' else None)
		zoo = [z for z in parallel(a.jobs, zoo_one, zoo_rows) if z[1] == 'diverge']
		defects = {}
		for path, _, kind, end in zoo:
			defects.setdefault(zid(path), (kind, end))
		# the generated programs on the target
		def gen_one(path):
			sub = tempfile.mkdtemp(dir=rwork)
			v, kinds = verdict(exe, copy_private(path, sub))
			return (path, v, kinds)
		results = parallel(a.jobs, gen_one, files)
		div = [(p, k) for p, v, kinds in results if v == 'diverge' for k in kinds]
		skips = sum(1 for _, v, _ in results if v == 'skip')
		# one window per (kind, segment label) cluster's first program
		clusters = {}
		for p, k in div:
			label = re.sub(r'^s\d+_\d+_', '', os.path.basename(p))
			clusters.setdefault((k, label), []).append(p)
		# a cluster can hold several defects of one kind (fixed at different times): the window of each of up to REPS of its programs,
		# spread across the cluster, so a defect behind another in the same cluster is still credited
		REPS = 8
		def cl_one(item):
			(kind, label), paths, path = item
			return (kind, label, len(paths), window(runners, at, path, tempfile.mkdtemp(dir=rwork), kind), path)
		jobs = []
		for (kind, label), paths in clusters.items():
			ordered = sorted(paths)
			picks = ordered if len(ordered) <= REPS else [ordered[k * len(ordered) // REPS] for k in range(REPS)]
			jobs += [((kind, label), paths, p) for p in picks]
		found = parallel(a.jobs, cl_one, jobs)
		exact, upper, leads = set(), set(), {}
		exact_old, upper_old = set(), set()   # without the compose band's segments and twins: what the other parts find
		for kind, label, count, end, example in found:
			cands = [d for d, (dk, de) in defects.items() if dk == kind and de == end]
			upper.update(cands)
			if len(cands) == 1:
				exact.update(cands)
			if not label.startswith('compose'):
				upper_old.update(cands)
				if len(cands) == 1:
					exact_old.update(cands)
			if end is None and not cands:
				leads.setdefault((kind, label), f'{kind} {label} x{count} e.g. {os.path.basename(example)}')
		print(f'[{target}] rediscovers {len(exact)} of {len(defects)} exact, {len(upper)} upper | zoo defects showing: {len(defects)} | '
		      f'generated: {len({p for p, _ in div})} divergent of {len(files)} ({skips} skips), {len(clusters)} clusters', flush=True)
		print(f'[{target}] without the compose band: rediscovers {len(exact_old)} exact, {len(upper_old)} upper', flush=True)
		print(f'[{target}] found: {" ".join(sorted(upper))}', flush=True)
		print(f'[{target}] missed: {" ".join(sorted(set(defects) - upper))}', flush=True)
		for lead in leads.values():
			print(f'[{target}] LEAD open on {names[-1]} and in no zoo row: {lead}', flush=True)
	print('REDISCOVER DONE', flush=True)


if __name__ == '__main__':
	main()
