<?php
/**
 * @file
 * Read the marked lines of the static copy tasks.
 *
 * Pure functions: text in, arrays out, no Drupal call and no query. The lines
 * are the backend's own words, each value of the site in them escaped once.
 * Nothing here decodes them: they are shown as they are, with no tag allowed.
 *
 * PHP 5.6 floor: this file is loaded under the Drush-8 backend.
 */

/**
 * The mark every line of a run's report starts with.
 */
define('HOSTING_STATIC_MARK', 'Static copy ###---### ');

/**
 * The most lines kept of one report.
 */
define('HOSTING_STATIC_LINES_MAX', 400);

/**
 * The report lines among a task's log messages, without their mark.
 *
 * @param array $messages
 *   The messages of one task revision, in order.
 *
 * @return array
 *   The lines, at most HOSTING_STATIC_LINES_MAX of them.
 */
function hosting_static_report_lines($messages) {
  $lines = array();
  foreach ((array) $messages as $message) {
    $message = (string) $message;
    $at = strpos($message, HOSTING_STATIC_MARK);
    if ($at === FALSE) {
      continue;
    }
    $line = substr($message, $at + strlen(HOSTING_STATIC_MARK));
    // One message is one line; what follows a line end is not the report's.
    $line = trim((string) strtok($line, "\r\n"));
    if ($line === '') {
      continue;
    }
    $lines[] = $line;
    if (count($lines) >= HOSTING_STATIC_LINES_MAX) {
      break;
    }
  }
  return $lines;
}

/**
 * What the panel acts on in a report.
 *
 * @param array $lines
 *   Lines from hosting_static_report_lines().
 *
 * @return array
 *   - end: "complete", "incomplete:<bound>" or ''.
 *   - continued: TRUE for a run that went on from an earlier one.
 *   - pages, mb: as printed, or ''.
 *   - checks: point => "pass", "fail", "not-judged" or "shown".
 *   - aliases: name => "differ" or "not-judged".
 *   - summary: the lines less the items listed under each point.
 */
function hosting_static_report_parse($lines) {
  $report = array(
    'end' => '',
    'continued' => FALSE,
    'pages' => '',
    'mb' => '',
    'checks' => array(),
    'aliases' => array(),
    'summary' => array(),
  );
  foreach ((array) $lines as $line) {
    if ($report['end'] === '' && preg_match('/^Run: (complete|incomplete(?::[a-z0-9-]+)?) after \d+ rounds/', $line, $m)) {
      $report['end'] = $m[1];
      $report['continued'] = substr($line, -31) === ', going on from an earlier run.';
    }
    elseif ($report['pages'] === '' && preg_match('/^Stored: (\d+) pages and files, ([0-9.]+) MB\.$/', $line, $m)) {
      $report['pages'] = $m[1];
      $report['mb'] = $m[2];
    }
    elseif (preg_match('/^The alias ([a-z0-9][a-z0-9.-]*) answers with a different front page; /', $line, $m)) {
      $report['aliases'][$m[1]] = 'differ';
    }
    elseif (preg_match('/^The alias ([a-z0-9][a-z0-9.-]*) was not asked: /', $line, $m)) {
      $report['aliases'][$m[1]] = 'not-judged';
    }
    elseif (preg_match('/^Check ([1-4]): (.*)$/', $line, $m)) {
      // The result of a point comes before its items, so only the first line
      // of a point is read as one.
      if (isset($report['checks'][$m[1]]) || !preg_match('/^(pass|fail|not-judged|shown), /', $m[2], $r)) {
        continue;
      }
      $report['checks'][$m[1]] = $r[1];
    }
    $report['summary'][] = $line;
  }
  return $report;
}

/**
 * The accepted form of a list of failed points.
 *
 * @param string|array $value
 *   A comma list, or an array of points.
 *
 * @return array
 *   Only p2, p3, p4, stale and alias:<host name>, each once.
 */
function hosting_static_points($value) {
  $points = array();
  foreach (is_array($value) ? $value : explode(',', (string) $value) as $point) {
    $point = is_string($point) ? strtolower(trim($point)) : '';
    if (preg_match('/^(?:p[234]|stale|alias:[a-z0-9](?:[a-z0-9.-]{0,251}[a-z0-9])?)$/D', $point)) {
      $points[$point] = $point;
    }
  }
  return array_values($points);
}

/**
 * The points a report names as failed.
 *
 * Point 1 is shown and never enforced: an address can be gone from the live
 * site too.
 */
function hosting_static_report_failed($report) {
  $failed = array();
  foreach (array(2, 3, 4) as $n) {
    if (isset($report['checks'][$n]) && $report['checks'][$n] !== 'pass') {
      $failed[] = 'p' . $n;
    }
  }
  foreach ($report['aliases'] as $alias => $verdict) {
    $failed[] = 'alias:' . $alias;
  }
  return hosting_static_points($failed);
}

/**
 * What a Replace with static copy says in its log.
 *
 * @param array $messages
 *   The messages of one task revision, in order.
 *
 * @return array
 *   - backup: the file name of the last backup, or ''.
 *   - backup_mb: its size as printed, or ''.
 *   - refused: the points it was refused for.
 */
function hosting_static_cutover_parse($messages) {
  $result = array('backup' => '', 'backup_mb' => '', 'refused' => array());
  foreach ((array) $messages as $message) {
    $message = (string) $message;
    if (preg_match('#The last backup of \S+ is /\S*/([^/\s]+) \(([0-9.]+) MB\)\.#', $message, $m)) {
      $result['backup'] = $m[1];
      $result['backup_mb'] = $m[2];
    }
    if (preg_match('/Content of \S+ changed on \S+, after the copy was made: /', $message)) {
      $result['refused'][] = 'stale';
    }
    if (preg_match('/The copy failed its check: (.*)\. Refresh the copy, or /', $message, $m)) {
      foreach (explode('; ', $m[1]) as $item) {
        if (preg_match('/^point ([234]) \(/', $item, $p)) {
          $result['refused'][] = 'p' . $p[1];
        }
        elseif (preg_match('/^the alias (\S+) (?:answers with another front page|was not compared)$/', $item, $p)) {
          $result['refused'][] = 'alias:' . $p[1];
        }
      }
    }
  }
  $result['refused'] = hosting_static_points($result['refused']);
  return $result;
}

/**
 * Whether a certificate verifies for a site's name.
 *
 * @param array|false $info
 *   What openssl_x509_parse() returned.
 * @param string $name
 *   The site's name.
 * @param int $now
 *   The time to judge its dates at.
 *
 * @return string
 *   "ok" for a certificate signed by another party, valid now, that covers
 *   the name; "open" for every other one.
 */
function hosting_static_certificate_state($info, $name, $now) {
  if (!is_array($info) || empty($info['subject']) || empty($info['issuer'])) {
    return 'open';
  }
  // The panel's stand-in certificate is signed by itself.
  if ($info['subject'] == $info['issuer']) {
    return 'open';
  }
  if (empty($info['validFrom_time_t']) || empty($info['validTo_time_t'])
    || $info['validFrom_time_t'] > $now || $info['validTo_time_t'] <= $now) {
    return 'open';
  }
  $names = array();
  if (!empty($info['extensions']['subjectAltName'])) {
    foreach (explode(',', $info['extensions']['subjectAltName']) as $entry) {
      $entry = trim($entry);
      if (stripos($entry, 'DNS:') === 0) {
        $names[] = strtolower(trim(substr($entry, 4)));
      }
    }
  }
  elseif (isset($info['subject']['CN']) && is_string($info['subject']['CN'])) {
    $names[] = strtolower($info['subject']['CN']);
  }
  $name = strtolower($name);
  $dot = strpos($name, '.');
  $parent = ($dot === FALSE) ? '' : '*' . substr($name, $dot);
  foreach ($names as $covered) {
    if ($covered === $name || ($parent !== '' && $covered === $parent)) {
      return 'ok';
    }
  }
  return 'open';
}
