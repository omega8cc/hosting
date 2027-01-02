<?php
/**
 * @file
 * What a task makes beside the site or platform it was started on, or where its
 * own site lives on.
 *
 * Read alone, from what the panel keeps anyway: the arguments of the tasks, the
 * records of sites and platforms, and the table of static copies. Nothing is
 * written for it while a task runs, so no task can fail because of it.
 */

/**
 * What each of some tasks makes.
 *
 * A name is told to whoever sees the task, a number and an address only to who
 * may open the record.
 *
 * @param array $tasks
 *   Loaded tasks, or rows of hosting_api_task_columns().
 *
 * @return array
 *   A list for each task, under its key in $tasks. Each entry has:
 *   - as: "new" for what was not there before, "itself" where the task's own
 *     site lives on as this other one.
 *   - kind: "site" or "platform".
 *   - name, address, nid: of the record; the last two NULL while it is not
 *     there.
 *   - state: "waits" or "runs" like the task; once that has ended "there",
 *     "failed" when nothing was made, or "gone" when it was deleted since.
 */
function hosting_api_makes($tasks) {
  $makes = array_fill_keys(array_keys($tasks), array());
  $some = array();
  foreach ($tasks as $key => $task) {
    // One that was cancelled before it began makes nothing.
    if (hosting_api_makes_way($task->task_type) !== '' && ($task->task_status != HOSTING_TASK_WARNING || $task->executed)) {
      $some[$key] = $task;
    }
  }
  if (!$some) {
    return $makes;
  }
  $args = hosting_api_makes_arguments($some);
  $plans = array();
  $wanted = array('title' => array(), 'source' => array(), 'nid' => array());
  foreach ($some as $key => $task) {
    $plan = hosting_api_makes_plan($task, $args[$task->vid]);
    if ($plan) {
      $plans[$key] = $plan;
      if (isset($plan['by'])) {
        $wanted[$plan['by']][] = $plan['value'];
      }
    }
  }
  $records = hosting_api_makes_records($wanted);
  $nids = array();
  foreach ($plans as $key => $plan) {
    $plans[$key]['record'] = isset($plan['by']) ? hosting_api_makes_find($some[$key], $plan, $records[$plan['by']]) : NULL;
    if ($plans[$key]['record']) {
      $nids[] = $plans[$key]['record']->nid;
    }
  }
  hosting_api_read_objects($nids);
  foreach ($plans as $key => $plan) {
    $entry = hosting_api_makes_entry($some[$key], $plan);
    if ($entry) {
      $makes[$key][] = $entry;
    }
  }
  return $makes;
}

/**
 * The way a type of task tells what it makes, or '' for one that makes nothing.
 */
function hosting_api_makes_way($type) {
  $ways = array(
    'clone' => 'copy',
    'backdrop_upgrade' => 'copy',
    'backdrop_d6_upgrade' => 'copy',
    'grav_copy_upgrade' => 'copy',
    'txp_upgrade' => 'copy',
    'static_copy' => 'static_copy',
    'static_cutover' => 'static_cutover',
    'platform_successor' => 'platform',
    'drupal_upgrade' => 'platform',
    'drupal_upgrade_return' => 'return',
  );
  return isset($ways[$type]) ? $ways[$type] : '';
}

/**
 * The arguments of some tasks, keyed by revision number.
 */
function hosting_api_makes_arguments($tasks) {
  $args = array();
  foreach ($tasks as $task) {
    $args[$task->vid] = array();
  }
  foreach (db_query('SELECT vid, name, value FROM {hosting_task_arguments} WHERE vid IN (:vids)', array(':vids' => array_keys($args))) as $row) {
    $args[$row->vid][$row->name] = (string) $row->value;
  }
  return $args;
}

/**
 * What a task is to make, as its arguments have it, and how to look for it.
 *
 * @return array|null
 *   Keys as, kind and name; by and value, for hosting_api_makes_records(); and
 *   failed, when the task itself says that nothing came of it. NULL when there
 *   is nothing to tell.
 */
function hosting_api_makes_plan($task, $args) {
  $args += array_fill_keys(array('new_uri', 'upgrade_run', 'name', 'target_platform', 'build_name', 'successor', 'successor_run', 'successor_name', 'successor_end', 'return_run', 'return_end', 'return_copy_nid', 'return_domain'), '');
  $way = hosting_api_makes_way($task->task_type);
  if ($way === 'copy' || $way === 'static_copy') {
    // The copy an Upgrade keeps as the way back is no new site to go to.
    if ($args['new_uri'] === '' || $args['upgrade_run'] !== '') {
      return NULL;
    }
    // As the site will be called: a subdirectory address is turned round.
    $name = hosting_site_get_domain($args['new_uri']);
    $plan = array('as' => 'new', 'kind' => 'site', 'name' => $name);
    return $plan + ($way === 'copy' ? array('by' => 'title', 'value' => $name) : array('by' => 'source', 'value' => $task->rid));
  }
  if ($way === 'platform') {
    // An Upgrade makes a platform only where that was chosen. Its form stores
    // the name of a new one with every choice, a ready platform's too.
    if ($task->task_type === 'drupal_upgrade' && $args['target_platform'] !== 'build') {
      return NULL;
    }
    $plan = array('as' => 'new', 'kind' => 'platform');
    // A repeated task carries the arguments of the one before: they count only
    // where this very task has written them.
    if ($args['successor'] !== '' && $args['successor_run'] == $task->nid) {
      // A build that failed leaves nothing, or a record that waits to be
      // deleted; one that was cut off did not come to say how it ended.
      $failed = $task->task_status == HOSTING_TASK_ERROR && !in_array($args['successor_end'], array('enabled', 'kept_locked'), TRUE);
      return $plan + array('name' => $args['successor_name'], 'by' => 'nid', 'value' => $args['successor'], 'failed' => $failed);
    }
    $name = trim(preg_replace('/\s+/', ' ', $args[$task->task_type === 'drupal_upgrade' ? 'build_name' : 'name']));
    return $name === '' ? NULL : $plan + array('name' => $name);
  }
  // The other two: which site has the name is settled at their end.
  if (!hosting_api_task_is_finished($task->task_status)) {
    return NULL;
  }
  $plan = array('as' => 'itself', 'kind' => 'site', 'name' => $args['return_domain']);
  if ($way === 'static_cutover') {
    return $plan + array('by' => 'source', 'value' => $task->rid);
  }
  if ($args['return_run'] != $task->nid || $args['return_end'] !== 'back') {
    return NULL;
  }
  return $plan + array('by' => 'nid', 'value' => $args['return_copy_nid']);
}

/**
 * The records some tasks may have made, each way to look for them asked once.
 *
 * @param array $wanted
 *   Lists under title (of sites), source (the numbers of sites that may have a
 *   static copy) and nid (of sites and platforms).
 *
 * @return array
 *   Under the same three, records with nid, type, title, created and deleted; a
 *   static copy's also with source_nid, promoted and run_task.
 */
function hosting_api_makes_records($wanted) {
  $records = array('title' => array(), 'source' => array(), 'nid' => array());
  if ($wanted['title']) {
    $records['title'] = db_query("SELECT n.nid, n.type, n.title, n.created, s.status = :deleted AS deleted
      FROM {node} n INNER JOIN {hosting_site} s ON s.vid = n.vid
      WHERE n.type = 'site' AND n.title IN (:titles) ORDER BY n.nid", array(
        ':deleted' => HOSTING_SITE_DELETED,
        ':titles' => array_unique($wanted['title']),
      ))->fetchAll();
  }
  if ($wanted['source'] && module_exists('hosting_static')) {
    $records['source'] = db_query('SELECT n.nid, n.type, n.title, n.created, s.status = :deleted AS deleted, c.source_nid, c.promoted, c.run_task
      FROM {hosting_static_copy} c INNER JOIN {node} n ON n.nid = c.nid INNER JOIN {hosting_site} s ON s.vid = n.vid
      WHERE c.source_nid IN (:nids) ORDER BY n.nid', array(
        ':deleted' => HOSTING_SITE_DELETED,
        ':nids' => array_unique($wanted['source']),
      ))->fetchAll();
  }
  if ($wanted['nid']) {
    $records['nid'] = db_query("SELECT n.nid, n.type, n.title, n.created, CASE n.type WHEN 'site' THEN s.status = :deleted ELSE p.status = :gone END AS deleted
      FROM {node} n LEFT JOIN {hosting_site} s ON s.vid = n.vid LEFT JOIN {hosting_platform} p ON p.vid = n.vid
      WHERE n.nid IN (:nids)", array(
        ':deleted' => HOSTING_SITE_DELETED,
        ':gone' => HOSTING_PLATFORM_DELETED,
        ':nids' => array_unique($wanted['nid']),
      ))->fetchAll();
  }
  return $records;
}

/**
 * The record a task has made, or NULL.
 *
 * @param array $records
 *   Those found the way the plan names.
 */
function hosting_api_makes_find($task, $plan, $records) {
  $found = NULL;
  $best = 0;
  foreach ($records as $record) {
    if ($plan['by'] === 'nid') {
      $fits = (int) ($record->nid == $plan['value'] && $record->type === $plan['kind']);
    }
    elseif ($plan['by'] === 'title') {
      $fits = (int) ($record->title === $plan['value'] && hosting_api_makes_is_of($record, $task));
    }
    elseif ($record->source_nid != $plan['value']) {
      $fits = 0;
    }
    elseif ($plan['as'] === 'itself') {
      $fits = (int) ($record->promoted > 0);
    }
    else {
      // A run brings the copy that is there up to date, so a copy has many
      // tasks and knows the last. When there was another one before, each task
      // has the one it named.
      $fits = ($record->run_task == $task->nid ? 2 : 0) + ($record->title === $plan['name'] ? 1 : 0);
    }
    if ($fits && $fits >= $best) {
      $best = $fits;
      $found = $record;
    }
  }
  return $found;
}

/**
 * Whether a site of the right name was made by this very run of a copying task.
 *
 * The process that runs the task saves the site when all else is done, and
 * Drupal writes down the start of that process as the time it was made. So it
 * has a later number than the task, and a time between the moment the task was
 * asked for and the one it was taken at. A site somebody made of that name
 * before or after is another one.
 *
 * One can have been made in between, by a person or by another such task, and
 * then this one fails. So a task that did not end well is asked for more: its
 * own last save has the same time as the site it made, to the second.
 */
function hosting_api_makes_is_of($site, $task) {
  if ($site->nid <= $task->nid || $site->created < $task->created || $site->created > $task->executed + 5) {
    return FALSE;
  }
  return in_array($task->task_status, array(HOSTING_TASK_SUCCESS, HOSTING_TASK_WARNING)) || $site->created == $task->changed;
}

/**
 * What is said of the one thing a task makes.
 *
 * @return array|null
 *   NULL when nothing is known: the task has ended well and no record has that
 *   name, so the site has another one by now or its record was taken away.
 */
function hosting_api_makes_entry($task, $plan) {
  $failed = !empty($plan['failed']);
  $record = $failed ? NULL : $plan['record'];
  $there = $record && !$record->deleted;
  if ($task->task_status == HOSTING_TASK_QUEUED) {
    $state = 'waits';
  }
  elseif (!hosting_api_task_is_finished($task->task_status)) {
    $state = 'runs';
  }
  elseif ($there) {
    $state = 'there';
  }
  elseif ($record || (isset($plan['by']) && $plan['by'] === 'nid' && !$failed)) {
    $state = 'gone';
  }
  elseif ($plan['as'] === 'new' && $task->task_status == HOSTING_TASK_ERROR) {
    $state = 'failed';
  }
  else {
    return NULL;
  }
  $object = $there ? hosting_api_object($record->nid) : NULL;
  $nid = $object ? $object['nid'] : NULL;
  return array(
    'as' => $plan['as'],
    'kind' => $plan['kind'],
    'name' => hosting_api_text($record ? $record->title : $plan['name']),
    // What a site is served at can be another name than its own.
    'address' => $nid !== NULL && $plan['kind'] === 'site' ? $object['name'] : NULL,
    'nid' => $nid,
    'state' => $state,
  );
}
