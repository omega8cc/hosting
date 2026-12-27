<?php
/**
 * @file
 * Which sites could go to a newer release, as the panel's own Upgrade judges it.
 *
 * That judgement reads each platform's files and compares each site's packages:
 * far too much for a list. It is made by a queue of the panel, for the whole
 * account at once, and kept in a table; a request reads the table alone.
 *
 * Kept for each site and each platform are the places it could go to, in the
 * order the judge names them, up to the first one that is open to everybody:
 * nobody is told of one behind that. Which of them are open to the person who
 * asks is looked up when they ask, and so is whether they may start the task.
 *
 * Judged again after a change (hosting_api_newer_changed()). A judgement that
 * took long waits longer for the next one, up to ten minutes.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');

/**
 * At least and at most so many seconds from the start of one judgement to the
 * next, and how many times as long as one takes.
 */
define('HOSTING_API_NEWER_SOON', 60);
define('HOSTING_API_NEWER_LATE', 600);
define('HOSTING_API_NEWER_PAUSE', 100);

/**
 * For how long the end of a row of Verify tasks is waited for.
 */
define('HOSTING_API_NEWER_ROW', 21600);

/**
 * For how long the last judgement is believed without another one: the queue
 * is off then, or fails.
 */
define('HOSTING_API_NEWER_OLD', 172800);

/**
 * Whether a judgement is due now.
 *
 * Asked at every run of the panel's dispatcher, so a few small questions.
 */
function hosting_api_newer_due() {
  $last = db_query('SELECT created, took FROM {hosting_api_newer_event} WHERE nid = 0 ORDER BY id DESC')->fetchObject();
  if (!$last) {
    return TRUE;
  }
  // One without a time broke off, and is not begun again at once.
  $pause = $last->took ? min(HOSTING_API_NEWER_LATE, max(HOSTING_API_NEWER_SOON, HOSTING_API_NEWER_PAUSE * $last->took / 1000)) : HOSTING_API_NEWER_LATE;
  if (time() - $last->created < $pause) {
    return FALSE;
  }
  $since = db_query('SELECT MIN(created) FROM {hosting_api_newer_event} WHERE nid <> 0')->fetchField();
  if (!$since) {
    $since = $last->took ? hosting_api_newer_unheard($last->created) : $last->created;
  }
  if (!$since) {
    // The lists that allow and forbid upgrades are files, changed by hand.
    return time() - $last->created >= 86400;
  }
  return time() - $since > HOSTING_API_NEWER_ROW || !hosting_api_newer_verifying();
}

/**
 * When the first task has ended in an error since a time, or NULL.
 *
 * For those that ended without a word to anybody: BOA's guard on the server
 * marks a task that has lost its runner in the table alone, where the panel's
 * own code is out of work.
 */
function hosting_api_newer_unheard($judged) {
  return db_query('SELECT MIN(t.executed + t.delta) FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid WHERE t.task_status = :error AND t.executed > :long AND t.executed + t.delta >= :judged AND t.task_type NOT IN (:idle)', array(
    ':error' => HOSTING_TASK_ERROR,
    ':idle' => hosting_api_newer_idle(),
    // So long a task may have run, or lain there.
    ':long' => $judged - 7 * 86400,
    ':judged' => $judged,
  ))->fetchField();
}

/**
 * Whether platforms are being verified one after the other, as after the Verify
 * of their server. One judgement at the end does for all of them, and none
 * reads the packages of a platform while they are written.
 *
 * One that hangs is not waited for, nor one that waits in a queue that stands
 * still. Whichever task runs, or ran last, shows that it does not: the Verify
 * of the server itself, before the first platform.
 */
function hosting_api_newer_verifying() {
  $tasks = "FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid INNER JOIN {hosting_platform} p ON p.nid = t.rid WHERE t.task_type = 'verify' AND ";
  if (db_query_range('SELECT 1 ' . $tasks . 't.task_status = :running AND t.executed > :since', 0, 1, array(':running' => HOSTING_TASK_PROCESSING, ':since' => time() - 3600))->fetchField()) {
    return TRUE;
  }
  if (!db_query_range('SELECT 1 ' . $tasks . 't.task_status = :queued', 0, 1, array(':queued' => HOSTING_TASK_QUEUED))->fetchField()) {
    return FALSE;
  }
  $any = 'FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid WHERE ';
  foreach (db_query('SELECT t.pid, t.executed ' . $any . 't.task_status = :running', array(':running' => HOSTING_TASK_PROCESSING)) as $task) {
    // The Migrate of a large site can take hours.
    if ($task->executed > time() - 3600 || hosting_task_runner_alive($task->pid)) {
      return TRUE;
    }
  }
  return (bool) db_query_range('SELECT 1 ' . $any . 't.task_status IN (:ended) AND t.executed > :day AND t.executed + t.delta > :since', 0, 1, array(
    ':ended' => array(HOSTING_TASK_SUCCESS, HOSTING_TASK_ERROR, HOSTING_TASK_WARNING),
    ':day' => time() - 86400,
    ':since' => time() - 600,
  ))->fetchField();
}

/**
 * Judges the whole account and keeps the outcome.
 *
 * What was kept before stays until the new rows are there, all at once: one
 * that is killed has changed nothing, and its changes are still noted.
 *
 * @return bool
 *   FALSE when another one is at it.
 */
function hosting_api_newer_refresh() {
  // Asked for twice, as in hosting_api_try_lock(). No longer than the queue's
  // own lock: both outlive a run that was killed.
  if (!lock_acquire('hosting_api_newer', 900) || !lock_acquire('hosting_api_newer', 900)) {
    return FALSE;
  }
  // What changes from here on is for the next one.
  $seen = array();
  $noted = array();
  $twice = array();
  foreach (db_query('SELECT id, nid, took FROM {hosting_api_newer_event} ORDER BY id') as $event) {
    $seen[] = $event->id;
    // Of what has changed twice the first row does, and none is kept of a
    // judgement that broke off: else the table grows while none ends.
    if ($event->nid ? isset($noted[$event->nid]) : !$event->took) {
      $twice[] = $event->id;
    }
    $noted[$event->nid] = TRUE;
  }
  hosting_api_newer_seen($twice);
  // How long it took is written when it has ended.
  $row = db_insert('hosting_api_newer_event')->fields(array('nid' => 0, 'created' => time(), 'took' => 0))->execute();
  $start = microtime(TRUE);
  $user = $GLOBALS['user'];
  $saving = drupal_save_session(FALSE);
  // Who may go where is asked when somebody looks.
  $GLOBALS['user'] = user_load(1);
  $rows = hosting_api_newer_judge();
  $GLOBALS['user'] = $user;
  drupal_save_session($saving);
  hosting_api_newer_keep($rows, $seen);
  db_update('hosting_api_newer_event')
    ->fields(array('took' => max(1, (int) (1000 * (microtime(TRUE) - $start)))))
    ->condition('id', $row)
    ->execute();
  hosting_api_newer_seen($seen);
  lock_release('hosting_api_newer');
  return TRUE;
}

/**
 * Takes away the notes that are seen to.
 */
function hosting_api_newer_seen($ids) {
  foreach (array_chunk($ids, 1000) as $some) {
    db_delete('hosting_api_newer_event')->condition('id', $some, 'IN')->execute();
  }
}

/**
 * Works out where every site could go, and most of the sites of each platform.
 *
 * @return array
 *   Keyed by the number of the site or platform, a list of places with the keys
 *   platform and version, the first one first.
 */
function hosting_api_newer_judge() {
  $rows = array();
  // To these not everybody may go.
  $kept_to = array_flip(db_query('SELECT DISTINCT pid FROM {hosting_platform_client_access}')->fetchCol());
  $panels = hosting_api_platform_panels();
  $on = array();
  foreach (db_query('SELECT n.nid, s.platform FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.status = :enabled ORDER BY s.platform, n.nid', array(':enabled' => HOSTING_SITE_ENABLED)) as $row) {
    if (!isset($panels[$row->platform]) && !hosting_site_is_leftover($row->nid)) {
      $on[$row->platform][] = $row->nid;
    }
  }
  foreach ($on as $platform => $nids) {
    $judge = hosting_api_newer_judge_of(hosting_api_kind($platform));
    if ($judge === '') {
      continue;
    }
    $all = array();
    foreach (array_chunk($nids, 50) as $some) {
      foreach (node_load_multiple($some) as $site) {
        $places = hosting_api_newer_places($judge, $site);
        if (!$places) {
          continue;
        }
        $rows[$site->nid] = hosting_api_newer_cut($places, $kept_to);
        if (preg_match('/^back-[0-9]+\.temp\./', hosting_site_clean_domain($site->title))) {
          // The way back of an upgrade goes nowhere with the others.
          continue;
        }
        foreach ($places as $place) {
          $ready = isset($all[$place['platform']]) ? $all[$place['platform']]['ready'] + 1 : 1;
          $all[$place['platform']] = $place + array('ready' => $ready);
          $all[$place['platform']]['ready'] = $ready;
        }
      }
      // With hundreds of platforms the verdicts on one site are a megabyte.
      drupal_static_reset('hosting_tasks_extra_drupal_upgrade_targets');
      entity_get_controller('node')->resetCache($some);
    }
    drupal_static_reset('hosting_tasks_extra_drupal_upgrade_judged');
    if ($all) {
      // As the dialog of "Upgrade all sites" lists them: the one most can go
      // to, then the newest, then the one it found first.
      uasort($all, function ($a, $b) {
        if ($a['ready'] !== $b['ready']) {
          return $b['ready'] - $a['ready'];
        }
        $newer = version_compare($b['version'], $a['version']);
        return $newer ? $newer : $a['found'] - $b['found'];
      });
      $rows[$platform] = hosting_api_newer_cut($all, $kept_to);
    }
  }
  return $rows;
}

/**
 * Where one site could go, or nothing where that cannot be judged: one site is
 * no reason to say nothing of all the others.
 */
function hosting_api_newer_places($judge, $site) {
  try {
    return $judge($site);
  }
  catch (Exception $e) {
    watchdog_exception('hosting_api', $e);
  }
  // PHP 5.6 has no such class and never matches it.
  catch (Throwable $e) {
    watchdog('hosting_api', 'The newer release of @site was not judged: @why', array('@site' => $site->title, '@why' => $e->getMessage()), WATCHDOG_ERROR);
  }
  return array();
}

/**
 * Who judges the upgrades of a system, or '' where the panel has nobody.
 *
 * A Drupal below 10, Backdrop and Grav have none: their sites are moved, or
 * upgraded to what the server holds, and nothing says beforehand which release
 * that would be.
 */
function hosting_api_newer_judge_of($kind) {
  $judges = array(
    'drupal' => array('hosting_tasks_extra_drupal_upgrade_targets', 'hosting_api_newer_judge_drupal'),
    'textpattern' => array('_hosting_txp_upgrade_targets', 'hosting_api_newer_judge_textpattern'),
  );
  return isset($judges[$kind]) && function_exists($judges[$kind][0]) ? $judges[$kind][1] : '';
}

/**
 * Where the Upgrade of a site of Drupal 10 or later could take it.
 */
function hosting_api_newer_judge_drupal($site) {
  $found = hosting_tasks_extra_drupal_upgrade_targets($site, $GLOBALS['user']);
  $places = array();
  $order = array_flip(array_keys($found['targets']));
  foreach ($found['ready'] as $nid) {
    $places[] = array('platform' => (int) $nid, 'version' => $found['targets'][$nid]['release'], 'found' => $order[$nid]);
  }
  return $places;
}

/**
 * Where the Upgrade of a Textpattern site could take its copy.
 */
function hosting_api_newer_judge_textpattern($site) {
  $places = array();
  if (hosting_txp_platform_version($site->platform) !== '') {
    foreach (array_keys(_hosting_txp_upgrade_targets($site)) as $nid) {
      $version = hosting_txp_platform_version($nid);
      if ($version !== '') {
        $places[] = array('platform' => (int) $nid, 'version' => $version, 'found' => count($places));
      }
    }
  }
  usort($places, function ($a, $b) {
    return version_compare($b['version'], $a['version']);
  });
  return $places;
}

/**
 * The places up to the first one everybody may use.
 */
function hosting_api_newer_cut($places, $kept_to) {
  $some = array();
  foreach ($places as $place) {
    $some[] = array('platform' => $place['platform'], 'version' => $place['version']);
    if (!isset($kept_to[$place['platform']])) {
      break;
    }
  }
  return $some;
}

/**
 * Puts the rows of a judgement in the place of those of the last one.
 *
 * But for what has changed since it began: what it says of that is over.
 *
 * @param array $rows
 *   As hosting_api_newer_judge() gives them.
 * @param array $seen
 *   The notes that were there when it began.
 */
function hosting_api_newer_keep($rows, $seen) {
  $were = array();
  foreach (db_query('SELECT nid, platform, version FROM {hosting_api_newer} ORDER BY nid, delta') as $row) {
    $were[$row->nid][] = array('platform' => (int) $row->platform, 'version' => $row->version);
  }
  $new = array();
  $changed = hosting_api_newer_since($seen);
  $rows = array_diff_key($rows, $changed);
  $were = array_diff_key($were, $changed);
  foreach ($rows as $nid => $places) {
    if (isset($were[$nid]) && $were[$nid] === $places) {
      unset($were[$nid]);
    }
    else {
      $new[$nid] = $places;
    }
  }
  $transaction = db_transaction();
  try {
    foreach (array_chunk(array_keys($were), 1000) as $some) {
      db_delete('hosting_api_newer')->condition('nid', $some, 'IN')->execute();
    }
    foreach (array_chunk($new, 500, TRUE) as $some) {
      $insert = db_insert('hosting_api_newer')->fields(array('nid', 'delta', 'platform', 'version'));
      foreach ($some as $nid => $places) {
        foreach ($places as $delta => $place) {
          $insert->values(array($nid, $delta, $place['platform'], $place['version']));
        }
      }
      $insert->execute();
    }
    // Whoever takes such a row away from here on waits for the end of this. Who
    // did it before the row was there has noted it.
    foreach (array_chunk(array_keys(array_intersect_key($new, hosting_api_newer_since($seen))), 1000) as $some) {
      db_delete('hosting_api_newer')->condition('nid', $some, 'IN')->execute();
    }
  }
  catch (Exception $e) {
    $transaction->rollback();
    throw $e;
  }
}

/**
 * What has changed since a judgement began, keyed by number.
 */
function hosting_api_newer_since($seen) {
  $changed = array();
  $seen = array_flip($seen);
  foreach (db_query('SELECT id, nid FROM {hosting_api_newer_event} WHERE nid <> 0') as $event) {
    if (!isset($seen[$event->id])) {
      $changed[$event->nid] = TRUE;
    }
  }
  return $changed;
}

/**
 * Forgets a judgement that none has renewed for days: the queue is off, or each
 * one breaks off. The notes go as well, and all is judged, as at first.
 */
function hosting_api_newer_forget() {
  $last = db_query('SELECT MAX(created) FROM {hosting_api_newer_event} WHERE nid = 0 AND took > 0')->fetchField();
  $first = $last ? $last : db_query('SELECT MIN(created) FROM {hosting_api_newer_event}')->fetchField();
  if ($first && time() - $first > HOSTING_API_NEWER_OLD) {
    db_delete('hosting_api_newer')->execute();
    db_delete('hosting_api_newer_event')->execute();
  }
}

/**
 * The platforms named as a place to go to that this person may use, keyed by
 * number: enabled, for one of their clients or for everybody, and of a system
 * whose Upgrade they may start.
 *
 * @param bool $whole
 *   Of one site, or of all sites of a platform at once.
 */
function hosting_api_newer_open($whole = FALSE) {
  $open = &drupal_static(__FUNCTION__, array());
  $uid = $GLOBALS['user']->uid . ($whole ? ' all' : '');
  if (!isset($open[$uid])) {
    module_load_include('inc', 'hosting_site', 'hosting_site.form');
    $may = array(
      'drupal' => user_access($whole ? 'create drupal_upgrade_all task' : 'create drupal_upgrade task'),
      // It has none for a whole platform.
      'textpattern' => user_access('create txp_upgrade task'),
    );
    $open[$uid] = array();
    foreach (hosting_site_open_platforms(db_query('SELECT DISTINCT platform FROM {hosting_api_newer}')->fetchCol(), user_load($GLOBALS['user']->uid)) as $nid) {
      $kind = hosting_api_kind($nid);
      if (!empty($may[$kind])) {
        $open[$uid][$nid] = TRUE;
      }
    }
  }
  return $open[$uid];
}

/**
 * The platforms with a place to go to of which this person hears: those they may
 * change. On the page of any other there is nothing for them to start.
 */
function hosting_api_newer_platforms() {
  $mine = &drupal_static(__FUNCTION__, array());
  $uid = $GLOBALS['user']->uid;
  if (!isset($mine[$uid])) {
    $mine[$uid] = array();
    $open = array_keys(hosting_api_newer_open(TRUE));
    if ($open) {
      $query = db_select('node', 'n')->fields('n', array('nid'))->distinct();
      $query->join('hosting_api_newer', 'k', 'k.nid = n.nid');
      // As node_access('update'), for all of them in one question.
      $mine[$uid] = $query->condition('n.type', 'platform')
        ->condition('k.platform', $open, 'IN')
        ->addTag('node_access')
        ->addMetaData('op', 'update')
        ->execute()
        ->fetchCol();
    }
  }
  return $mine[$uid];
}

/**
 * Where some sites or platforms could go, for the person who asks.
 *
 * @param array $nids
 *   Their numbers.
 * @param bool $whole
 *   These are platforms.
 *
 * @return array
 *   Keyed by number, for those that could: nid, the platform's, and release.
 */
function hosting_api_newer_of($nids, $whole = FALSE) {
  if ($whole) {
    $nids = array_intersect($nids, hosting_api_newer_platforms());
  }
  $open = $nids ? hosting_api_newer_open($whole) : array();
  $found = array();
  if ($open) {
    foreach (db_query('SELECT nid, platform, version FROM {hosting_api_newer} WHERE nid IN (:nids) ORDER BY nid, delta', array(':nids' => $nids)) as $row) {
      if (!isset($found[$row->nid]) && isset($open[$row->platform])) {
        $found[$row->nid] = array('nid' => (int) $row->platform, 'release' => hosting_api_text($row->version));
      }
    }
  }
  return $found;
}

/**
 * Leaves in a query of platforms those with a newer release.
 */
function hosting_api_newer_only_platforms($query) {
  $mine = hosting_api_newer_platforms();
  return $mine ? $query->condition('n.nid', $mine, 'IN') : $query->where('1 = 0');
}

/**
 * Leaves in a query of sites those that could go to a newer release.
 */
function hosting_api_newer_only($query) {
  $open = array_keys(hosting_api_newer_open());
  if (!$open) {
    return $query->where('1 = 0');
  }
  return $query->condition('n.nid', db_select('hosting_api_newer', 'k')->fields('k', array('nid'))->condition('k.platform', $open, 'IN'), 'IN');
}
