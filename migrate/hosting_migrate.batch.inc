<?php
/**
 * @file
 * Implemented batch migration of sites.
 */

/**
 * Batch migration of sites between platforms.
 */
function hosting_migrate_platform($form, $form_state, $node) {
  $step = isset($form_state['storage']['step']) ? $form_state['storage']['step'] : 1;

  // Each step is a page of its own and can be left without queuing anything.
  $form['cancel'] = array(
    '#type' => 'link',
    '#title' => t('Cancel'),
    '#href' => 'node/' . $node->nid,
    '#weight' => 100,
  );

  // Step 1 - choose target platform
  if ($step == 1) {
    $result = db_query("SELECT count(nid) as site_count FROM {hosting_site} WHERE status = :status AND verified > :verified AND platform = :platform", array(':status' => HOSTING_SITE_ENABLED, ':verified' => 0, ':platform' => $node->nid))->fetch();

    if ($result->site_count == 0) {
      $form['no_sites'] = array(
        '#markup' => t('This platform does not have any sites that can be migrated.'),
      );
      return $form;
    }

    // TODO: hosting_get_enabled_platforms should be sufficient here, except
    // that we haven't implemented node-level access control on platforms yet.
    // See: http://drupal.org/node/725952.
    if (function_exists('_hosting_get_allowed_platforms')) {
      $platforms = _hosting_get_allowed_platforms();
    }
    else {
      $platforms = _hosting_get_enabled_platforms();
    }
    // Neither the one the sites stand on, which is not in the list when it is
    // locked, nor the panel's own is a place to move them to.
    $platforms = array_diff_key($platforms, array($node->nid => 1, (int) hosting_get_hostmaster_platform_nid() => 1));
    if ($platforms) {
      $form['#current_platform'] = $node;
      $form['description'] = array(
        '#type' => 'item',
        '#description' => 'You may want to read our <a href="https://docs.boa.io/using/sites-and-platforms/cloning-and-migrating" target=_blank><strong>best recipes for disaster</strong></a> before going further. You can perform a batch migration of sites from this source platform to a different target platform using this form, but if you wish to do that securely, always <i>Clone</i> one of them in its <strong>current</strong> platform, then test <i>Migrate</i> of the cloned copy first and check if the cloned copy works fine, before you will try that with your live sites. This seems tedious, but it is much easier and faster than recovering from some disaster.',
      );
      $form['target_platform'] = array(
        '#type' => 'radios',
        '#required' => TRUE,
        '#title' => t('Platform'),
        '#description' => t('Choose where you want to migrate the sites on this platform to'),
        '#options' => $platforms,
      );
      $form['submit'] = array(
        '#type' => 'submit',
        '#value' => t('Submit'),
      );
    }
    else {
      $form['no_platforms'] = array(
        '#markup' => t('There are no alternate platforms to migrate to.'),
      );
    }
  }

  // Step 2 - review sites that pass or fail the requirements to be migrated
  if ($step == 2) {
    $title = array(
      'passed' => t("The following sites will be migrated"),
      'failed' => t("The following sites will not be migrated"),
    );
    $header = array(t('Site'), t('Upgrades'), t('Warnings'), t('Errors'), t('Actions'));
    $options['attributes']['class'] = 'hosting-package-comparison-link';
    foreach (array('passed', 'failed') as $type) {
      if (isset($form_state['storage'][$type]) && count($form_state['storage'][$type])) {

        $rows = array();

        foreach ($form_state['storage'][$type] as $site_id => $url) {
          $form['output'][$type]['title'] = array(
            '#type' => 'markup',
            '#markup' => '<h2>' . $title[$type] . '</h2>',
          );
          $status = $form_state['storage']['status'][$site_id];
          $row = array(array(
              'data' => $url,
              'class' => array('hosting-status'),
            ), $status['upgrade'], $status['missing'], $status['error']);
          if (isset($form_state['storage']['instance'][$site_id])) {
            // The compare page reads a site against a profile instance.
            $link = l(t('Compare'), 'hosting/migrate/compare/' . $site_id . '/' . $form_state['storage']['instance'][$site_id], $options);
          }
          else {
            $link = '';
          }
          // Not in the numbers: why it stays although its packages could go.
          if (!empty($form_state['storage']['why'][$site_id])) {
            $link .= ($link === '' ? '' : '<br />') . check_plain($form_state['storage']['why'][$site_id]);
          }
          $row[] = $link;
          $rows[] = array(
            'data' => $row,
            'class' => array('hosting-' . _hosting_migrate_site_list_class($status)),
          );
        }
        $form['output'][$type]['table'] = array(
          '#type' => 'markup',
          '#markup' => theme('table', array('header' => $header, 'rows' => $rows, 'attributes' => array('class' => array('hosting-table')))),
        );

      }
    }
    if (!empty($form_state['storage']['passed'])) {
      $form['submit'] = array(
        '#type' => 'submit',
        '#value' => t('Submit'),
      );
    }

  }

  // Step 3 - All migrate tasks have been created, show the target platform.
  if ($step == 3) {
    drupal_goto('node/' . $form_state['storage']['target_platform']);
  }
  return $form;
}

function _hosting_migrate_site_list_class($status) {
  if ($status['error']) {
    return 'error';
  }
  if ($status['missing']) {
    return 'warning';
  }
  return 'success';
}

/**
 * Implements hook_submit().
 */
function hosting_migrate_platform_submit($form, &$form_state) {
  $step = isset($form_state['storage']['step']) ? $form_state['storage']['step'] : 1;
  switch ($step) {
    case 1:
      $form_state['storage']['current_platform'] = $form['#current_platform']->nid;
      $form_state['storage']['target_platform'] = $form_state['values']['target_platform'];
      $max_per_batch = 5;
      $result = db_query("SELECT n.nid, n.title FROM  {hosting_site} s LEFT JOIN {node} n ON n.nid=s.nid WHERE platform = :platform AND s.status = :status and s.verified > :verified ORDER BY n.title", array(':platform' => $form['#current_platform']->nid, ':status' => HOSTING_SITE_ENABLED, ':verified' => 0));
      $operations = array();
      while ($site = $result->fetch()) {
        $operations[] = array(
          'hosting_migrate_platform_batch',
          array($site->nid, $form_state['values']['target_platform'], $form['#current_platform']->nid),
        );
      }
      if (count($operations)) {
        $batch = array(
          'operations' => $operations,
          'finished' => 'hosting_migrate_platform_finished',
          'title' => t('Checking for sites that can be migrated.'),
          'init_message' => t('Retrieving list of sites.'),
          'progress_message' => t('Evaluated @current out of @total sites.'),
          'error_message' => t('Bulk migration has encountered an error.'),
          'file' => drupal_get_path('module', 'hosting_migrate') . '/hosting_migrate.batch.inc',
        );
        batch_set($batch);
      }
      break;
    case 2:
      // Create a task node for logging purposes.
      $current = $form_state['storage']['current_platform'];
      $target = $form_state['storage']['target_platform'];

      $task = hosting_add_task($current, 'migrate', array('target_platform' => $target), HOSTING_TASK_SUCCESS);
      if (!$task) {
        // Nothing can be queued now, and the messages say why: the list of
        // sites stays, to be submitted again.
        $form_state['rebuild'] = TRUE;
        return;
      }

      $operations = array();
      foreach ($form_state['storage']['passed'] as $nid => $url) {
        $operations[] = array(
          'hosting_migrate_platform_submit_batch',
          array($nid, $form_state['storage']['target_platform'], $url, $task->vid),
        );
      }

      if (count($operations)) {
        $batch = array(
          'operations' => $operations,
          'finished' => 'hosting_migrate_platform_submit_finished',
          'title' => t('Submitting sites for migration.'),
          'init_message' => t('Retrieving list of sites.'),
          'progress_message' => t('Submitted @current out of @total sites.'),
          'error_message' => t('Bulk migration has encountered an error.'),
          'file' => drupal_get_path('module', 'hosting_migrate') . '/hosting_migrate.batch.inc',
        );
        batch_set($batch);
      }

      break;
  }
  $form_state['rebuild'] = TRUE;
  $form_state['storage']['step'] = $step + 1;
}

/**
 * Batch callback for platform migration submission.
 */
function hosting_migrate_platform_submit_batch($site_id, $target_platform, $url, $platform_task_vid, &$context) {
  $done = hosting_migrate_platform_queue(node_load($site_id), $target_platform, $url, $platform_task_vid);
  $context['results'][$done['task'] ? 'queued' : 'refused'][] = $done['url'] . ($done['why'] === '' ? '' : ' (' . $done['why'] . ')');
}

/**
 * Queues the Migrate of one site of a platform, and logs it on the platform.
 *
 * @param object $site
 *   The site node.
 * @param int $target_platform
 *   The platform it goes to.
 * @param string $url
 *   Its name, which stays.
 * @param int $platform_task_vid
 *   The revision of the task that stands for the whole run on the platform.
 *
 * @return array
 *   'task', what hosting_add_task() gave, or FALSE; 'url'; and 'why' nothing
 *   was queued, or '' where the panel's messages say it.
 */
function hosting_migrate_platform_queue($site, $target_platform, $url, $platform_task_vid) {
  if (function_exists('idna_convert_encode')) {
    $url = idna_convert_encode($url);
  }
  $task = FALSE;
  // Two lists with the same site can be sent at once. Let go when the request
  // ends: by then the other one sees this task. Asked for twice, as a lock kept
  // in Redis can be given to both, and only the second question tells.
  $lock = 'hosting_migrate:' . $site->nid;
  if (lock_acquire($lock, 60) && lock_acquire($lock, 60)) {
    $from = db_query('SELECT rid FROM {hosting_task} WHERE vid = :vid', array(':vid' => $platform_task_vid))->fetchField();
    $why = hosting_migrate_platform_refusal($site, $target_platform, $from);
  }
  else {
    $why = t('Something else is being changed about this site at the moment.');
  }
  if ($why === '') {
    $task = hosting_add_task($site->nid, 'migrate', array(
      'target_platform' => $target_platform,
      'new_uri' => $url,
      'new_db_server' => $site->db_server,
    ));
  }
  if ($task) {
    hosting_task_log($platform_task_vid, 'success', t("Migrate task for !url created", array('!url' => $url)));
  }
  else {
    hosting_task_log($platform_task_vid, 'warning', t("No Migrate task for !url was created", array('!url' => $url)) . ($why === '' ? '' : ': ' . $why));
  }
  return array('task' => $task, 'url' => $url, 'why' => $why);
}

/**
 * Why no Migrate is queued for a site of a list now, whatever its packages say.
 *
 * Asked when the list is made and again before each task is queued: the page
 * can stand open for hours, and the sites go on without it.
 *
 * @param object $site
 *   The site node.
 * @param int $target_platform
 *   The platform it is to go to.
 * @param int $from
 *   The platform the list is of.
 *
 * @return string
 *   A sentence in plain text, or ''.
 */
function hosting_migrate_platform_refusal($site, $target_platform, $from) {
  $now = db_query('SELECT s.platform, s.status, s.verified FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE n.nid = :nid', array(':nid' => $site->nid))->fetchObject();
  if (!$now || $now->platform != $from) {
    return t('The site is not on this platform.');
  }
  if ($now->status != HOSTING_SITE_ENABLED || !$now->verified) {
    return t('The site is not enabled, or was never verified.');
  }
  $busy = hosting_migrate_platform_busy($site->nid);
  if ($busy !== '') {
    $known = hosting_available_tasks('site');
    return t('A task of this site is waiting or running: !task.', array('!task' => isset($known[$busy]['title']) ? $known[$busy]['title'] : $busy));
  }
  // The task would refuse it at its start.
  if (function_exists('hosting_tasks_extra_drupal_upgrade_left_platforms') && in_array($target_platform, hosting_tasks_extra_drupal_upgrade_left_platforms($site))) {
    return t('This site was upgraded away from that platform: a Migrate back would put its upgraded database under the older code.');
  }
  return '';
}

/**
 * The type of a task that keeps a Migrate of the same site away, or ''.
 *
 * Each of them moves the site or takes a copy of it. Where sites of Drupal 10
 * and later can be upgraded, the list is that of the Upgrade.
 */
function hosting_migrate_platform_busy($nid) {
  if (function_exists('hosting_tasks_extra_drupal_upgrade_busy')) {
    return hosting_tasks_extra_drupal_upgrade_busy($nid);
  }
  foreach (array('migrate', 'clone', 'restore', 'backup', 'delete') as $type) {
    if (hosting_task_outstanding($nid, $type)) {
      return $type;
    }
  }
  return '';
}

/**
 * Batch finished callback for platform migration submission.
 */
function hosting_migrate_platform_submit_finished($success, $results, $operations) {
  if (!empty($results['queued'])) {
    drupal_set_message(t('The sites have been added to the task queue to be migrated'));
  }
  if (!empty($results['refused'])) {
    drupal_set_message(t('No Migrate task was queued for: @sites', array('@sites' => implode(', ', $results['refused']))), 'error');
  }
}

/**
 * The install profile of a site as another platform has it.
 *
 * @return object|false
 *   The package instance, of a renamed profile where the old name is gone, or
 *   FALSE.
 */
function hosting_migrate_profile_instance($site, $platform) {
  $instance = hosting_package_instance_load(
    array(
    'i.rid' => $platform,
    'r.type' => 'platform',
    'n.nid' => $site->profile,
    'platform_own' => TRUE,
  ));
  if (!$instance) {
    // Check if there is a possibly renamed profile available
    $profile = node_load($site->profile);
    $instance = hosting_package_instance_load(
      array(
      'i.rid' => $platform,
      'r.type' => 'platform',
      'p.old_short_name' => $profile->short_name,
      'platform_own' => TRUE,
    ));
  }
  return $instance;
}

/**
 * Batch comparison of site packages between platforms to determine
 * if the site can be migrated to the target platform or not.
 */
function hosting_migrate_platform_batch($site_id, $target_platform, $from) {
  $site = node_load($site_id);
  $batch = &batch_get();
  $judged = hosting_migrate_platform_judge($site, $target_platform, $from);
  $batch['form_state']['storage']['status'][$site->nid] = $judged['status'];
  $batch['form_state']['storage']['why'][$site->nid] = $judged['beside'];
  if ($judged['instance']) {
    $batch['form_state']['storage']['instance'][$site->nid] = $judged['instance'];
  }
  $batch['form_state']['storage'][$judged['passed'] ? 'passed' : 'failed'][$site->nid] = hosting_site_get_domain($site->title);
  if ($judged['passed']) {
    return TRUE;
  }
}

/**
 * Whether a site can go to another platform with "Migrate Sites".
 *
 * @param object $site
 *   The site node.
 * @param int $target_platform
 *   The platform it is to go to.
 * @param int $from
 *   The platform the list is of.
 *
 * @return array
 *   'passed'; 'why' not, a sentence in plain text, or ''; 'status' with the
 *   numbers 'error', 'missing' and 'upgrade'; 'instance', the install profile's
 *   on that platform, or 0; and 'beside', what the panel's own list says beside
 *   the numbers: 'why', but where they tell it themselves.
 */
function hosting_migrate_platform_judge($site, $target_platform, $from) {
  $failed = array('passed' => FALSE, 'why' => '', 'status' => array('error' => 1, 'missing' => 0, 'upgrade' => 0), 'instance' => 0, 'beside' => '');
  // First, as a site that is disabled or being deleted closes the task, which
  // says nothing of the reason.
  $why = hosting_migrate_platform_refusal($site, $target_platform, $from);
  // A site whose Migrate task is denied by the task's own access callback
  // (a Grav or Textpattern site, where the backend refuses the task) fails
  // the evaluation here, so the batch never queues a task that can only
  // fail. The per-site dialog consults the same callback through the menu.
  if (!hosting_task_type_access($site, 'migrate')) {
    $failed['why'] = $why === '' ? t('This task cannot be started for this site, or not by you.') : $why;
    $failed['beside'] = $failed['why'];
    return $failed;
  }
  // Determine whether the install profile is available on the target platform
  $instance = hosting_migrate_profile_instance($site, $target_platform);
  if (!$instance) {
    $failed['why'] = $why === '' ? t('That platform does not have the install profile of the site.') : $why;
    $failed['beside'] = $why === '' ? t('Profile not found') : $why;
    return $failed;
  }
  $status = hosting_package_comparison($site->nid, $instance->iid, 'site', 'profile');
  $profile = node_load($site->profile);
  // If there were no errors, this site passes and can be migrated. The
  // hostmaster site can not be upgraded via the interface.
  $beside = $why;
  if ($why !== '') {
    // It stays, and its numbers are shown.
  }
  elseif ($status['error']) {
    $why = format_plural((int) $status['error'], 'The database of 1 of its modules is newer than the code there.', 'The database of @count of its modules is newer than the code there.');
  }
  elseif ($profile->short_name == 'hostmaster') {
    $why = t('The control panel itself cannot be moved.');
    $beside = $why;
  }
  return array(
    'passed' => $why === '',
    'why' => $why,
    'beside' => $beside,
    'status' => $status,
    'instance' => $instance->iid,
  );
}
