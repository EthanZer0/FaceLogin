export type DiagnosticEvent = {
  event?: string;
  timestamp?: string;
  time?: number;
  attempt?: number;
  operation?: number;
  code?: string;
  status?: number;
  ok?: boolean;
  acknowledged?: boolean;
  notification?: number;
  reason?: string;
};

const titles: Record<string, string> = {
  "session.notification": "diag.event.sessionNotification",
  "auth.contextStarted": "diag.event.contextStarted",
  "auth.contextBound": "diag.event.contextBound",
  "auth.contextInvalidated": "diag.event.contextInvalidated",
  "service.started": "ui.event.service.started",
  "service.stopped": "ui.event.service.stopped",
  "resident.started": "diag.event.residentReady",
  "resident.startFailed": "diag.event.residentFailed",
  "resident.sessionFailed": "diag.event.sessionStartFailed",
  "auth.sessionStopFailed": "diag.event.sessionStopFailed",
  "auth.workerFailed": "diag.event.workerFailed",
  "auth.autoClaim": "diag.event.autoClaim",
  "auth.terminalAckFailed": "diag.event.ackFailed",
  "auth.submissionReported": "ui.event.auth.submissionReported",
  "auth.submissionUnreported": "ui.event.auth.submissionUnreported",
  "loginEntry.started": "diag.event.entryStarted",
  "loginEntry.completed": "diag.event.entryCompleted",
  "loginEntry.bootEvidence": "diag.event.bootChecked",
  "store.facesDamaged": "diag.event.facesDamaged",
  "request.failed": "ui.event.request.failed",
  "enrollment.captured": "ui.event.enrollment.captured",
  "enrollment.performance": "ui.event.enrollment.performance",
};
const errors = new Set([
  "auth.contextInvalidated",
  "request.failed",
  "resident.startFailed",
  "resident.sessionFailed",
  "auth.sessionStopFailed",
  "auth.workerFailed",
  "auth.terminal",
  "auth.terminalAckFailed",
]);
const warnings = new Set(["store.facesDamaged", "auth.submissionUnreported"]);

export function describeEvent(entry: DiagnosticEvent) {
  const event = entry.event ?? "";
  const rejected =
    typeof entry.status === "number" && entry.status >>> 31 === 1;
  const failed = errors.has(event) || rejected;
  const caution = warnings.has(event) || entry.ok === false;
  const timeout = event === "auth.terminal" && entry.code === "vision.timeout";
  const cancelled =
    (event === "auth.terminal" || event === "request.failed") &&
    entry.code === "auth.cancelled";
  let title = Object.hasOwn(titles, event)
    ? titles[event]
    : "diag.event.generic";
  if (event === "auth.terminal")
    title = timeout ? "diag.event.timeout" : "diag.event.authFailed";
  if (event === "auth.submissionReported" && typeof entry.status === "number")
    title = rejected
      ? "diag.event.windowsRejected"
      : "diag.event.windowsAccepted";
  if (cancelled) title = "diag.event.cancelled";
  const contextReasons: Record<string, string> = {
    invalidSession: "diag.context.invalidSession",
    activeConsoleChanged: "diag.context.activeConsoleChanged",
    epochChanged: "diag.context.epochChanged",
    ownerQueryFailed: "diag.context.ownerQueryFailed",
    ownerChanged: "diag.context.ownerChanged",
    candidateOwnerMismatch: "diag.context.candidateOwnerMismatch",
  };
  return {
    title,
    severity: cancelled
      ? "info"
      : failed
        ? "error"
        : caution
          ? "warning"
          : "info",
    reason:
      event === "auth.contextInvalidated"
        ? contextReasons[entry.reason ?? ""]
        : timeout
          ? "diag.event.retry"
          : cancelled
            ? undefined
            : entry.code,
  } as const;
}

export function groupEvents(
  events: DiagnosticEvent[],
  locale: string,
  t: (key: string) => string,
  errorsOnly = false,
  now = new Date(),
) {
  const time = new Intl.DateTimeFormat(locale, {
    hour: "2-digit",
    minute: "2-digit",
    second: "2-digit",
    hourCycle: "h23",
  });
  const day = new Intl.DateTimeFormat(locale, {
    year: "numeric",
    month: "short",
    day: "numeric",
  });
  const full = new Intl.DateTimeFormat(locale, {
    year: "numeric",
    month: "short",
    day: "numeric",
    hour: "2-digit",
    minute: "2-digit",
    second: "2-digit",
    hourCycle: "h23",
    timeZoneName: "short",
  });
  const yesterday = new Date(now);
  yesterday.setDate(now.getDate() - 1);
  const duplicateRequests = new Set<DiagnosticEvent>();
  for (let index = 0; index < events.length; ++index) {
    const terminal = events[index];
    const terminalTime = terminal.time;
    if (
      terminal.event !== "auth.terminal" ||
      !terminal.attempt ||
      !terminal.code ||
      terminalTime === undefined
    )
      continue;
    // BeginAuthentication is operation 8. Only group a uniquely correlated request
    // in the same short terminal-delivery window, leaving the raw snapshot intact.
    const matches = events
      .slice(0, index)
      .filter(
        (entry) =>
          entry.event === "request.failed" &&
          entry.operation === 8 &&
          entry.attempt === terminal.attempt &&
          entry.code === terminal.code &&
          entry.time !== undefined &&
          entry.time <= terminalTime &&
          terminalTime - entry.time <= 5000,
      );
    if (matches.length === 1) duplicateRequests.add(matches[0]);
  }
  const groups = new Map<
    string,
    {
      label: string;
      rows: {
        key: string;
        timestamp?: string;
        time: string;
        fullTime: string;
        title: string;
        severity: string;
        reason?: string;
      }[];
    }
  >();
  const repetitions = new Map<string, number>();
  for (const entry of [...events].reverse()) {
    if (duplicateRequests.has(entry)) continue;
    const description = describeEvent(entry);
    if (errorsOnly && description.severity !== "error") continue;
    const date = new Date(entry.timestamp ?? "");
    const valid = Number.isFinite(date.getTime());
    const key = valid ? date.toDateString() : "";
    const group = groups.get(key) ?? {
      label: !valid
        ? t("diag.dateUnknown")
        : key === now.toDateString()
          ? t("diag.today")
          : key === yesterday.toDateString()
            ? t("diag.yesterday")
            : day.format(date),
      rows: [],
    };
    const signature = JSON.stringify(entry);
    const count = repetitions.get(signature) ?? 0;
    repetitions.set(signature, count + 1);
    const reason = description.reason ? t(description.reason) : undefined;
    group.rows.push({
      key: signature + count,
      timestamp: valid ? entry.timestamp : undefined,
      time: valid ? time.format(date) : "—",
      fullTime: valid ? full.format(date) : "",
      title: t(description.title),
      severity: description.severity,
      reason: reason === description.reason ? undefined : reason,
    });
    groups.set(key, group);
  }
  return [...groups].map(([key, group]) => ({ key, ...group }));
}

export function diagnosticRefresh<T>(
  request: () => Promise<T>,
  update: (value: T) => void,
  failed: () => void,
  loading: (value: boolean) => void,
  interval = 5000,
) {
  let active = false;
  let pending = false;
  let revision = 0;
  let timer: ReturnType<typeof setTimeout> | undefined;
  async function refresh() {
    if (!active || pending) return;
    clearTimeout(timer);
    pending = true;
    loading(true);
    const started = revision;
    try {
      const value = await request();
      if (active && started === revision) update(value);
    } catch {
      if (active && started === revision) failed();
    } finally {
      pending = false;
      loading(false);
      if (active) {
        if (started !== revision) void refresh();
        else timer = setTimeout(refresh, interval);
      }
    }
  }
  return {
    refresh,
    setActive(value: boolean) {
      if (active === value) return;
      active = value;
      ++revision;
      clearTimeout(timer);
      if (active) void refresh();
    },
  };
}
